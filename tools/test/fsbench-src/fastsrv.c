#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <thread.h>
#include <9p.h>
#include "fast.h"

/* Ohut 9P-sovitin FAST-moottorille.  lib9p:n tiedostopuuta ei käytetä,
 * koska sen walkfile ja createfile hakevat lapsia lineaarisesti; nimihaku
 * käyttää moottorin hajautustaulua.  Tutkimuskäyttöön: vain omistaja voi
 * liittää, eikä ryhmä- tai muiden käyttäjien oikeuksia tarkisteta. */
typedef struct Aux Aux;
struct Aux {
	u32int	oid;
	long	index;		/* hakemistoluvun kohdistin */
	u32int	cursor;
};

static Fast *fs;
static Srv fastsrv;
static char *owner;
static int instrument;

static Qid
mkqid(u32int oid)
{
	Qid q;
	Obj *o;

	o = &fs->obj[oid];
	q.path = (uvlong)o->gen<<32 | oid;
	q.vers = o->vers;
	q.type = o->mode>>24;
	return q;
}

static void
mkdir9(u32int oid, Dir *d)
{
	Obj *o;

	o = &fs->obj[oid];
	d->qid = mkqid(oid);
	d->mode = o->mode;
	d->atime = d->mtime = o->mtime;
	d->length = (o->mode & DMDIR) ? 0 : o->length;
	d->name = estrdup9p(o->name);
	d->uid = estrdup9p(o->uid);
	d->gid = estrdup9p(o->uid);
	d->muid = estrdup9p(o->uid);
}

static Aux*
newaux(Fid *f, u32int oid)
{
	Aux *a;

	a = emalloc9p(sizeof *a);
	a->oid = oid;
	a->index = -1;
	a->cursor = Nil;
	f->aux = a;
	fastref(fs, oid);
	return a;
}

static void
fsattach(Req *r)
{
	if(strcmp(r->ifcall.uname, owner) || r->ifcall.aname[0]){
		respond(r, "local owner attach only");
		return;
	}
	newaux(r->fid, 0);
	r->fid->qid = r->ofcall.qid = mkqid(0);
	respond(r, nil);
}

static char*
fsclone(Fid *old, Fid *new)
{
	newaux(new, ((Aux*)old->aux)->oid);
	return nil;
}

static char*
fswalk1(Fid *f, char *name, Qid *qid)
{
	Aux *a;
	u32int next;

	a = f->aux;
	if(!(fs->obj[a->oid].mode & DMDIR))
		return "not a directory";
	if(strcmp(name, "..") == 0)
		next = fs->obj[a->oid].parent;
	else if((next = fastlookup(fs, a->oid, name)) == Nil)
		return "file does not exist";
	fastref(fs, next);
	fastunref(fs, a->oid);
	a->oid = next;
	*qid = f->qid = mkqid(next);
	return nil;
}

static void
fsopen(Req *r)
{
	Aux *a;
	char *err;

	a = r->fid->aux;
	if(r->ifcall.mode & ORCLOSE){
		respond(r, "remove-on-close unsupported");
		return;
	}
	if((r->ifcall.mode & OTRUNC) && !(fs->obj[a->oid].mode & DMDIR) &&
	   fasttrunc(fs, a->oid, 0, &err) < 0){
		respond(r, err);
		return;
	}
	r->ofcall.qid = r->fid->qid = mkqid(a->oid);
	respond(r, nil);
}

static void
fscreate(Req *r)
{
	Aux *a;
	u32int oid;
	char *err;

	a = r->fid->aux;
	if((r->ifcall.mode & ORCLOSE) || (r->ifcall.perm & ~(DMDIR|0777))){
		respond(r, "invalid mode or remove-on-close");
		return;
	}
	oid = fastcreate(fs, a->oid, r->ifcall.name, r->ifcall.perm, r->fid->uid, &err);
	if(oid == Nil){
		respond(r, err);
		return;
	}
	fastref(fs, oid);
	fastunref(fs, a->oid);
	a->oid = oid;
	r->ofcall.qid = r->fid->qid = mkqid(oid);
	respond(r, nil);
}

static int
dirgen(int n, Dir *d, void *v)
{
	Aux *a;
	u32int c;

	a = v;
	if(n == a->index && a->cursor != Nil)
		c = a->cursor;
	else if(n == a->index+1 && a->cursor != Nil)
		c = fs->obj[a->cursor].next;
	else{
		c = fs->obj[a->oid].first;
		for(a->index = 0; a->index < n && c != Nil; a->index++)
			c = fs->obj[c].next;
	}
	a->index = n;
	a->cursor = c;
	if(c == Nil)
		return -1;
	mkdir9(c, d);
	return 0;
}

static void
fsread(Req *r)
{
	Aux *a;

	a = r->fid->aux;
	if(fs->obj[a->oid].mode & DMDIR){
		dirread9p(r, dirgen, a);
		respond(r, nil);
		return;
	}
	r->ofcall.count = fastread(fs, a->oid, r->ofcall.data, r->ifcall.count, r->ifcall.offset);
	respond(r, nil);
}

static void
fswrite(Req *r)
{
	Aux *a;
	long n;
	char *err;

	a = r->fid->aux;
	n = fastwrite(fs, a->oid, r->ifcall.data, r->ifcall.count, r->ifcall.offset, &err);
	if(n < 0){
		respond(r, err);
		return;
	}
	r->ofcall.count = n;
	respond(r, nil);
}

static void
fsremove(Req *r)
{
	char *err;

	if(fastremove(fs, ((Aux*)r->fid->aux)->oid, &err) < 0)
		respond(r, err);
	else
		respond(r, nil);
}

static void
fsstat(Req *r)
{
	mkdir9(((Aux*)r->fid->aux)->oid, &r->d);
	respond(r, nil);
}

static void
fswstat(Req *r)
{
	Aux *a;
	Dir *d;
	Obj *o;
	char *err;

	a = r->fid->aux;
	d = &r->d;
	o = &fs->obj[a->oid];
	if(d->uid[0] || d->gid[0] || d->muid[0] || d->atime != ~0UL || d->mtime != ~0UL ||
	   d->mode != ~0UL && (d->mode & ~(DMDIR|0777) || (d->mode ^ o->mode) & DMDIR)){
		respond(r, "unsupported wstat");
		return;
	}
	if(d->length != ~0ULL && fasttrunc(fs, a->oid, d->length, &err) < 0){
		respond(r, err);
		return;
	}
	if(d->name[0] && fastrename(fs, a->oid, d->name, &err) < 0){
		respond(r, err);
		return;
	}
	if(d->mode != ~0UL){
		/* Tietue kirjoitetaan viimeisen viittauksen sulkeutuessa. */
		o->mode = d->mode;
		o->dirty = 1;
		if(fs->sync)
			fastflush(fs, a->oid);
	}
	respond(r, nil);
}

static void
fsdestroyfid(Fid *f)
{
	Aux *a;

	if((a = f->aux) == nil)
		return;
	fastunref(fs, a->oid);
	free(a);
}

static void
fsend(Srv*)
{
	if(instrument)
		fprint(2, "FAST-IO reads=%llud writes=%llud readbytes=%llud writebytes=%llud free=%ud\n",
			fs->reads, fs->writes, fs->rbytes, fs->wbytes, fs->nfree);
	fastclose(fs);
	fprint(2, "FAST-STOP\n");
}

static void
usage(void)
{
	fprint(2, "usage: fastsrv [-ifm] [-u 512|4096] [-w sync|clunk] [-n slots] [-s service] [volume]\n");
	exits("usage");
}

void
main(int argc, char **argv)
{
	int format, backend, sync, unit;
	u32int nslots;
	char *service;
	vlong t0;

	format = 0;
	backend = Bdisk;
	sync = 0;
	unit = Slot;
	nslots = 10000;
	service = "fast";
	ARGBEGIN{
	case 'i': instrument = 1; break;
	case 'f': format = 1; break;
	case 'm': backend = Bmem; format = 1; break;
	case 'u': unit = atoi(EARGF(usage())); break;
	case 'n': nslots = strtoul(EARGF(usage()), nil, 0); break;
	case 's': service = EARGF(usage()); break;
	case 'w':
		sync = strcmp(EARGF(usage()), "sync") == 0;
		break;
	default: usage();
	}ARGEND
	if(backend == Bdisk && argc != 1 || backend == Bmem && argc != 0)
		usage();
	owner = getuser();
	t0 = nsec();
	fs = fastopen(backend, argc ? argv[0] : nil, nslots, format, sync, unit);
	if(instrument)
		fprint(2, "FAST-OPEN ns=%lld slots=%ud free=%ud reads=%llud writes=%llud readbytes=%llud\n",
			nsec()-t0, fs->nslots, fs->nfree, fs->reads, fs->writes, fs->rbytes);
	fs->reads = fs->writes = fs->rbytes = fs->wbytes = 0;
	fastsrv.attach = fsattach;
	fastsrv.clone = fsclone;
	fastsrv.walk1 = fswalk1;
	fastsrv.open = fsopen;
	fastsrv.create = fscreate;
	fastsrv.read = fsread;
	fastsrv.write = fswrite;
	fastsrv.remove = fsremove;
	fastsrv.stat = fsstat;
	fastsrv.wstat = fswstat;
	fastsrv.destroyfid = fsdestroyfid;
	fastsrv.end = fsend;
	postmountsrv(&fastsrv, service, nil, 0);
	exits(nil);
}
