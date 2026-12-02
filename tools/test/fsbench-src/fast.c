#include <u.h>
#include <libc.h>
#include "fast.h"

/* Taustat: Bnull laskee vain I/O:t (kerros 1), Bmem kopioi RAMiin
 * (kerros 2) ja Bdisk käyttää devsd-osiota tai levykuvaa. */
static void
devio(Fast *f, vlong off, uchar *b, long n, int writing)
{
	long r;

	if(writing){
		f->writes++;
		f->wbytes += n;
	}else{
		f->reads++;
		f->rbytes += n;
	}
	switch(f->backend){
	case Bnull:
		if(!writing)
			memset(b, 0, n);
		return;
	case Bmem:
		if(writing)
			memmove(f->mem+off, b, n);
		else
			memmove(b, f->mem+off, n);
		return;
	}
	r = writing ? pwrite(f->fd, b, n, off) : pread(f->fd, b, n, off);
	if(r != n)
		sysfatal("fast: %s at %lld: %r", writing ? "write" : "read", off);
}

static void
put32(uchar *p, u32int v)
{
	p[0] = v; p[1] = v>>8; p[2] = v>>16; p[3] = v>>24;
}

static u32int
get32(uchar *p)
{
	return p[0] | p[1]<<8 | p[2]<<16 | (u32int)p[3]<<24;
}

/* Vapaa tietue säilyttää vain generationin, jotta uudelleenkäyttö saa uuden Qidin. */
static void
recput(Fast *f, u32int oid, uchar *p)
{
	Obj *o;

	memset(p, 0, Rec);
	if(oid >= f->nslots)
		return;
	o = &f->obj[oid];
	put32(p+8, o->gen);
	if(!(o->flags & Fused))
		return;
	memmove(p, "FR01", 4);
	put32(p+4, o->flags);
	put32(p+12, o->parent);
	put32(p+16, o->mode);
	put32(p+20, o->mtime);
	put32(p+24, o->vers);
	put32(p+28, o->length);
	strecpy((char*)p+32, (char*)p+32+Uidmax, o->uid);
	strecpy((char*)p+64, (char*)p+64+Namemax, o->name);
}

/* I/O-yksikkö sisältää unit/Rec tietuetta; RAM on kaikkien lähde, joten
 * yksikön kirjoitus ei tarvitse lukua. */
static void
recwrite(Fast *f, u32int oid)
{
	uchar s[Slot];
	u32int first, i, per;

	per = f->unit/Rec;
	first = oid - oid%per;
	for(i = 0; i < per; i++){
		recput(f, first+i, s+i*Rec);
		if(first+i < f->nslots)
			f->obj[first+i].dirty = 0;
	}
	devio(f, f->tablebase + (vlong)first*Rec, s, f->unit, 1);
}

static void
changed(Fast *f, u32int oid)
{
	f->obj[oid].dirty = 1;
	if(f->sync)
		recwrite(f, oid);
}

static u32int
hkey(Fast *f, u32int parent, char *name)
{
	u32int h;

	h = 2166136261U ^ parent*2654435761U;
	while(*name)
		h = (h ^ (uchar)*name++) * 16777619U;
	return h & f->hmask;
}

static void
hashin(Fast *f, u32int oid)
{
	u32int k;

	k = hkey(f, f->obj[oid].parent, f->obj[oid].name);
	f->obj[oid].hnext = f->hash[k];
	f->hash[k] = oid;
}

static void
hashout(Fast *f, u32int oid)
{
	u32int *l;

	for(l = &f->hash[hkey(f, f->obj[oid].parent, f->obj[oid].name)]; *l != Nil; l = &f->obj[*l].hnext)
		if(*l == oid){
			*l = f->obj[oid].hnext;
			return;
		}
	sysfatal("fast: hash chain lost %ud", oid);
}

static void
link(Fast *f, u32int oid)
{
	Obj *o, *p;

	o = &f->obj[oid];
	p = &f->obj[o->parent];
	o->prev = Nil;
	o->next = p->first;
	if(p->first != Nil)
		f->obj[p->first].prev = oid;
	p->first = oid;
	hashin(f, oid);
}

static void
unlink(Fast *f, u32int oid)
{
	Obj *o;

	o = &f->obj[oid];
	hashout(f, oid);
	if(o->prev != Nil)
		f->obj[o->prev].next = o->next;
	else
		f->obj[o->parent].first = o->next;
	if(o->next != Nil)
		f->obj[o->next].prev = o->prev;
	o->next = o->prev = Nil;
}

static int
validname(char *s)
{
	return s[0] && strlen(s) < Namemax && strchr(s, '/') == nil &&
		strcmp(s, ".") && strcmp(s, "..");
}

Fast*
fastopen(int backend, char *path, u32int nslots, int format, int sync, int unit)
{
	Fast *f;
	Dir *d;
	uchar *b, *p;
	vlong size, off;
	long chunk;
	u32int i, h, magic;
	Obj *o;

	f = mallocz(sizeof *f, 1);
	if(f == nil)
		sysfatal("fast: %r");
	f->backend = backend;
	f->sync = sync;
	if(unit != Sect && unit != Slot)
		sysfatal("fast: I/O unit %d", unit);
	f->unit = unit;
	f->fd = -1;
	if(backend == Bdisk){
		if((f->fd = open(path, ORDWR)) < 0)
			sysfatal("fast: open %s: %r", path);
		if(!format){
			b = malloc(Slot);
			if(b == nil || pread(f->fd, b, Slot, 0) != Slot || memcmp(b, "FASTFS01", 8))
				sysfatal("fast: foreign or malformed volume");
			nslots = get32(b+8);
			free(b);
		}
	}
	if(nslots < 2 || nslots > 1<<24)
		sysfatal("fast: slot count %ud", nslots);
	f->nslots = nslots;
	f->tablebase = Slot;
	f->database = f->tablebase + ((vlong)nslots*Rec + Slot-1)/Slot*Slot;
	size = f->database + (vlong)nslots*Slot;
	if(backend == Bdisk){
		if((d = dirfstat(f->fd)) == nil || d->length < size)
			sysfatal("fast: volume smaller than %lld bytes", size);
		free(d);
	}else if(backend == Bmem && (f->mem = mallocz(size, 1)) == nil)
		sysfatal("fast: memory volume: %r");
	f->obj = mallocz(nslots*sizeof(Obj), 1);
	for(h = 1; h < 2*nslots; h <<= 1)
		;
	f->hmask = h-1;
	f->hash = malloc(h*sizeof(u32int));
	f->free = malloc(nslots*sizeof(u32int));
	if(f->obj == nil || f->hash == nil || f->free == nil)
		sysfatal("fast: metadata allocation: %r");
	memset(f->hash, 0xFF, h*sizeof(u32int));
	for(i = 0; i < nslots; i++){
		o = &f->obj[i];
		o->first = o->next = o->prev = o->hnext = Nil;
	}
	chunk = 64*1024;
	b = mallocz(chunk, 1);
	if(b == nil)
		sysfatal("fast: %r");
	if(format){
		/* Muotoilu kirjoittaa vain superlohkon ja tietuetaulun; data-alueen
		 * slotteja ei nollata, koska pituus rajaa luvut ja kirjoitus nollaa
		 * vanhan EOF:n ja uuden datan välisen alueen. */
		memmove(b, "FASTFS01", 8);
		put32(b+8, nslots);
		put32(b+12, Slot);
		put32(b+16, Rec);
		devio(f, 0, b, Slot, 1);
		memset(b, 0, chunk);
		for(off = f->tablebase; off < f->database; off += chunk)
			devio(f, off, b, f->database-off < chunk ? f->database-off : chunk, 1);
		o = &f->obj[0];
		o->flags = Fused;
		o->gen = 1;
		o->mode = DMDIR|0775;
		o->mtime = time(0);
		o->name = strdup("/");
		strecpy(o->uid, o->uid+Uidmax, getuser());
		recwrite(f, 0);
	}else{
		for(off = f->tablebase; off < f->database; off += chunk){
			devio(f, off, b, f->database-off < chunk ? f->database-off : chunk, 0);
			for(p = b; p < b+chunk && p+Rec <= b+(f->database-off); p += Rec){
				i = (off - f->tablebase + (p-b))/Rec;
				if(i >= nslots)
					break;
				o = &f->obj[i];
				o->gen = get32(p+8);
				magic = memcmp(p, "FR01", 4) == 0;
				if(!magic)
					continue;
				if(memchr(p+32, 0, Uidmax) == nil || memchr(p+64, 0, Namemax) == nil)
					sysfatal("fast: malformed record %ud", i);
				o->flags = get32(p+4);
				o->parent = get32(p+12);
				o->mode = get32(p+16);
				o->mtime = get32(p+20);
				o->vers = get32(p+24);
				o->length = get32(p+28);
				strecpy(o->uid, o->uid+Uidmax, (char*)p+32);
				o->name = strdup((char*)p+64);
				if(!(o->flags & Fused) || o->length > Slot || (o->mode & DMDIR) && o->length)
					sysfatal("fast: malformed record %ud", i);
			}
		}
		if(!(f->obj[0].flags & Fused) || !(f->obj[0].mode & DMDIR))
			sysfatal("fast: malformed root");
		for(i = 1; i < nslots; i++){
			o = &f->obj[i];
			if(!(o->flags & Fused))
				continue;
			if(o->parent >= nslots || !(f->obj[o->parent].flags & Fused) ||
			   !(f->obj[o->parent].mode & DMDIR) || !validname(o->name))
				sysfatal("fast: malformed record %ud", i);
		}
		for(i = 1; i < nslots; i++){
			o = &f->obj[i];
			if(!(o->flags & Fused))
				continue;
			/* Avoimet fidit eivät säily uudelleenkäynnistyksessä. */
			if(o->flags & Forphan){
				o->flags = 0;
				o->gen++;
				free(o->name);
				o->name = nil;
				recwrite(f, i);
				continue;
			}
			if(f->obj[o->parent].flags & Forphan)
				sysfatal("fast: child of removed directory %ud", i);
			if(fastlookup(f, o->parent, o->name) != Nil)
				sysfatal("fast: duplicate name in record %ud", i);
			link(f, i);
		}
		/* Syklitarkistus: jokaisen polun on päädyttävä juureen. */
		for(i = 1; i < nslots; i++){
			if(!(f->obj[i].flags & Fused))
				continue;
			for(h = i, off = 0; h != 0; h = f->obj[h].parent)
				if(++off > nslots)
					sysfatal("fast: directory cycle at %ud", i);
		}
	}
	free(b);
	/* Pino palauttaa pienimmän vapaan slotin ensin. */
	for(i = nslots-1; i > 0; i--)
		if(!(f->obj[i].flags & Fused))
			f->free[f->nfree++] = i;
	return f;
}

void
fastclose(Fast *f)
{
	u32int i;

	for(i = 0; i < f->nslots; i++)
		if(f->obj[i].dirty)
			recwrite(f, i);
	if(f->fd >= 0)
		close(f->fd);
}

u32int
fastlookup(Fast *f, u32int dir, char *name)
{
	u32int i;

	for(i = f->hash[hkey(f, dir, name)]; i != Nil; i = f->obj[i].hnext)
		if(f->obj[i].parent == dir && strcmp(f->obj[i].name, name) == 0)
			return i;
	return Nil;
}

u32int
fastcreate(Fast *f, u32int dir, char *name, u32int mode, char *uid, char **err)
{
	Obj *o;
	u32int oid;

	if(!validname(name)){
		*err = "invalid name";
		return Nil;
	}
	if(!(f->obj[dir].mode & DMDIR) || f->obj[dir].unlinked){
		*err = "not an existing directory";
		return Nil;
	}
	if(fastlookup(f, dir, name) != Nil){
		*err = "file exists";
		return Nil;
	}
	if(f->nfree == 0){
		*err = "fixed slots exhausted";
		return Nil;
	}
	oid = f->free[--f->nfree];
	o = &f->obj[oid];
	if(o->gen == 0)
		o->gen = 1;
	o->flags = Fused;
	o->parent = dir;
	o->mode = mode;
	o->mtime = time(0);
	o->vers = 0;
	o->length = 0;
	o->name = strdup(name);
	strecpy(o->uid, o->uid+Uidmax, uid);
	o->refs = 0;
	o->unlinked = 0;
	o->first = Nil;
	link(f, oid);
	changed(f, oid);
	return oid;
}

long
fastread(Fast *f, u32int oid, void *buf, long n, vlong off)
{
	uchar tmp[Slot];
	Obj *o;
	vlong s0, e;

	o = &f->obj[oid];
	if(off < 0 || off >= o->length || n <= 0)
		return 0;
	if(n > o->length - off)
		n = o->length - off;
	s0 = off & ~(vlong)(f->unit-1);
	e = (off + n + f->unit-1) & ~(vlong)(f->unit-1);
	devio(f, f->database + (vlong)oid*Slot + s0, tmp, e-s0, 0);
	memmove(buf, tmp + (off-s0), n);
	return n;
}

/* Kirjoitus kattaa kokonaiset I/O-yksiköt.  Vanhan EOF:n ja kirjoituksen
 * välinen alue nollataan samassa kirjoituksessa, joten uudelleenkäytetyn
 * slotin vanha sisältö ei koskaan näy.  Osittaisille reunayksiköille
 * luetaan vain ne yksiköt, joissa on säilytettävää dataa. */
static void
rawwrite(Fast *f, u32int oid, uchar *src, long n, vlong off)
{
	uchar tmp[Slot];
	Obj *o;
	vlong old, start, end, s0, e, last, u;

	o = &f->obj[oid];
	u = f->unit;
	old = o->length;
	end = off + n;
	start = off < old ? off : old;
	s0 = start & ~(u-1);
	e = (end + u-1) & ~(u-1);
	memset(tmp, 0, e-s0);
	if(s0 < start){
		devio(f, f->database + (vlong)oid*Slot + s0, tmp, u, 0);
		if(old < s0+u)
			memset(tmp + (old-s0), 0, s0+u-old);
	}
	last = e - u;
	if(end < old && end % u && (last != s0 || s0 == start)){
		devio(f, f->database + (vlong)oid*Slot + last, tmp + (last-s0), u, 0);
		if(old < last+u)
			memset(tmp + (old-s0), 0, last+u-old);
	}
	if(src != nil)
		memmove(tmp + (off-s0), src, n);
	else
		memset(tmp + (off-s0), 0, n);
	devio(f, f->database + (vlong)oid*Slot + s0, tmp, e-s0, 1);
	if(end > old)
		o->length = end;
}

long
fastwrite(Fast *f, u32int oid, void *buf, long n, vlong off, char **err)
{
	Obj *o;

	o = &f->obj[oid];
	if(o->mode & DMDIR){
		*err = "is a directory";
		return -1;
	}
	if(off < 0 || n < 0 || off + n > Slot){
		*err = "fixed capacity exceeded";
		return -1;
	}
	if(n == 0)
		return 0;
	rawwrite(f, oid, buf, n, off);
	o->mtime = time(0);
	o->vers++;
	changed(f, oid);
	return n;
}

int
fasttrunc(Fast *f, u32int oid, vlong len, char **err)
{
	Obj *o;

	o = &f->obj[oid];
	if((o->mode & DMDIR) || len < 0 || len > Slot){
		*err = "invalid length or fixed capacity exceeded";
		return -1;
	}
	if(len > o->length)
		rawwrite(f, oid, nil, len - o->length, o->length);
	else
		o->length = len;
	o->mtime = time(0);
	o->vers++;
	changed(f, oid);
	return 0;
}

int
fastrename(Fast *f, u32int oid, char *name, char **err)
{
	Obj *o;
	u32int other;

	o = &f->obj[oid];
	if(oid == 0 || !validname(name)){
		*err = "invalid rename";
		return -1;
	}
	other = fastlookup(f, o->parent, name);
	if(other == oid)
		return 0;
	if(other != Nil){
		*err = "file exists";
		return -1;
	}
	hashout(f, oid);
	free(o->name);
	o->name = strdup(name);
	hashin(f, oid);
	changed(f, oid);
	return 0;
}

/* Poisto irrottaa nimen heti.  Tietue ja slotti vapautuvat, kun viimeinen
 * viittaus suljetaan; jos muita fidejä on auki, orpotila kirjoitetaan heti. */
int
fastremove(Fast *f, u32int oid, char **err)
{
	Obj *o;

	o = &f->obj[oid];
	if(oid == 0 || o->unlinked){
		*err = "cannot remove";
		return -1;
	}
	if((o->mode & DMDIR) && o->first != Nil){
		*err = "directory not empty";
		return -1;
	}
	unlink(f, oid);
	o->unlinked = 1;
	if(o->refs > 1){
		o->flags |= Forphan;
		recwrite(f, oid);
	}
	return 0;
}

void
fastref(Fast *f, u32int oid)
{
	f->obj[oid].refs++;
}

void
fastunref(Fast *f, u32int oid)
{
	Obj *o;

	o = &f->obj[oid];
	if(--o->refs > 0)
		return;
	if(o->unlinked){
		o->flags = 0;
		o->gen++;
		o->unlinked = 0;
		free(o->name);
		o->name = nil;
		recwrite(f, oid);
		f->free[f->nfree++] = oid;
	}else if(o->dirty)
		recwrite(f, oid);
}

void
fastflush(Fast *f, u32int oid)
{
	if(f->obj[oid].dirty)
		recwrite(f, oid);
}
