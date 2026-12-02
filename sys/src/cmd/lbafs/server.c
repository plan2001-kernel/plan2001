#include <u.h>
#include <libc.h>
#include <auth.h>
#include <fcall.h>
#include <thread.h>
#include <9p.h>
#include "disk.h"

typedef struct Object Object;
struct Object { ulong oid, generation; int removed; };
static Disk disk;
static Srv fs;
static char *owner;
static int instrument;
static uchar *seen;
static uvlong lookups, enumerations, lookupreads, lookupwrites, enumreads, enumwrites;

static void
save(File *f, uchar *b)
{
	Object *o=f->aux;
	memmove(b,"LBAOBJ02",8);
	put32(b+8,f->length); put32(b+12,f->mode); put32(b+16,f->mtime);
	put32(b+20,o->removed);
	memset(b+32,0,120);
	/* Names live only in parent directory records. */
	strecpy((char*)b+152,(char*)b+216,f->uid);
	put32(b+216,f->parent ? ((Object*)f->parent->aux)->oid : o->oid);
	put32(b+224,o->generation);
	blockio(&disk,o->oid,b,1);
}
static void
destroy(File *f)
{
	Object *o=f->aux;
	if(o == nil) return;
	if(o->removed){
		uchar b[Block];
		blockio(&disk,o->oid,b,0);
		if(!(f->mode&DMDIR)) datafree(&disk,b);
		dirfree(&disk,o->oid);
	}
	free(o);
}
static void
fsattach(Req *r)
{
	if(strcmp(r->ifcall.uname,owner) || r->ifcall.aname[0]){
		respond(r,"local owner attach only"); return;
	}
	r->ofcall.qid=r->fid->qid;
	respond(r,nil);
}
static void
fscreate(Req *r)
{
	ulong i, g;
	int depth;
	File *p;
	File *f;
	Object *o;
	uchar b[Block];
	if((r->ifcall.mode&ORCLOSE) || r->ifcall.perm & ~(DMDIR|0777) || strlen(r->ifcall.name)>127 ||
	   !r->ifcall.name[0] || strchr(r->ifcall.name,'/') ||
	   strcmp(r->ifcall.name,".")==0 || strcmp(r->ifcall.name,"..")==0){
		respond(r,"invalid name, mode or remove-on-close"); return;
	}
	if(((Object*)r->fid->file->aux)->removed){ respond(r,"directory removed"); return; }
	depth=0;
	for(p=r->fid->file;p!=fs.tree->root;p=p->parent) depth++;
	if((r->ifcall.perm&DMDIR) && depth>=256){ respond(r,"directory depth limit 256"); return; }
	f=walkfile((incref(r->fid->file), r->fid->file),r->ifcall.name);
	if(f){ closefile(f); respond(r,"file exists"); return; }
	if((g=newgeneration(&disk))==0){ respond(r,"identity exhausted"); return; }
	if((i=allocblock(&disk))==0){ respond(r,"image full"); return; }
	o=emalloc9p(sizeof *o); o->oid=i; o->generation=g; o->removed=0;
	f=createfile(r->fid->file,r->ifcall.name,r->fid->uid,r->ifcall.perm,o);
	if(f==nil){ freeblock(&disk,i); free(o); respond(r,"file exists"); return; }
	f->qid.path=((uvlong)g<<32)|i;
	memset(b,0,Block); save(f,b);
	if(dirinsert(&disk,((Object*)f->parent->aux)->oid,i,f->name)<0){
		o->removed=1; removefile(f); respond(r,"image full"); return;
	}
	closefile(r->fid->file); r->fid->file=f;
	r->ofcall.qid=f->qid;
	if(f->mode&DMDIR) r->fid->rdir=opendirfile(f);
	respond(r,nil);
}
static void
fsopen(Req *r)
{
	uchar b[Block];
	File *f=r->fid->file;
	if(r->ifcall.mode&ORCLOSE){ respond(r,"remove-on-close unsupported"); return; }
	if((r->ifcall.mode&OTRUNC) && !(f->mode&DMDIR)){
		blockio(&disk,((Object*)f->aux)->oid,b,0);
		dataresize(&disk,b,f->length,0);
		f->length=0; f->mtime=time(0); f->qid.vers++; save(f,b);
	}
	respond(r,nil);
}
static void
fsread(Req *r)
{
	uchar b[Block];
	File *f=r->fid->file;
	Object *o=f->aux;
	ulong n;
	if(r->ifcall.offset<0){ respond(r,"negative offset"); return; }
	blockio(&disk,o->oid,b,0);
	n=0;
	if((uvlong)r->ifcall.offset<f->length){
		n=f->length-r->ifcall.offset;
		if(n>r->ifcall.count) n=r->ifcall.count;
		dataread(&disk,b,r->ifcall.offset,(uchar*)r->ofcall.data,n);
	}
	r->ofcall.count=n;
	respond(r,nil);
}
static void
fswrite(Req *r)
{
	uchar b[Block];
	File *f=r->fid->file;
	Object *o=f->aux;
	vlong off=r->ifcall.offset;
	ulong n=r->ifcall.count;
	if(off<0 || (uvlong)off+n>0xFFFFFFFFULL){ respond(r,"file size limit exceeded"); return; }
	blockio(&disk,o->oid,b,0);
	if(datawrite(&disk,b,off,(uchar*)r->ifcall.data,n,f->length)<0){ respond(r,"image full"); return; }
	if(n && off+n>f->length) f->length=off+n;
	f->mtime=time(0); f->qid.vers++; save(f,b);
	r->ofcall.count=n; respond(r,nil);
}
static void
fsremove(Req *r)
{
	uchar b[Block];
	File *f=r->fid->file;
	Object *o=f->aux;
	if(f==fs.tree->root){ respond(r,"cannot remove root"); return; }
	if(o->removed){ respond(r,"already removed"); return; }
	if(f->nchild){ respond(r,"directory not empty"); return; }
	dirchange(&disk,((Object*)f->parent->aux)->oid,o->oid,nil);
	blockio(&disk,o->oid,b,0); o->removed=1; save(f,b);
	respond(r,nil);
}
/* lib9p serializes requests. File references pin unlinked objects and their
 * blocks, including directory readers; physical address reuse gets a fresh
 * persisted generation, never merely a new Qid.vers. */
static int
validname(char *s)
{
	return s[0] && strlen(s)<128 && !strchr(s,'/') &&
		strcmp(s,".") && strcmp(s,"..");
}
static void
fswstat(Req *r)
{
	File *f=r->fid->file, *other;
	Object *o=f->aux;
	Dir *d=&r->d;
	uchar b[Block];
	if(o->removed){ respond(r,"file removed"); return; }
	if(d->uid[0] || d->gid[0] || d->muid[0] || d->atime!=~0UL || d->mtime!=~0UL){
		respond(r,"ownership and times unsupported"); return;
	}
	if(d->mode!=~0UL && (strcmp(f->uid,r->fid->uid) ||
	   (d->mode&~(DMDIR|0777)) || ((d->mode^f->mode)&DMDIR))){
		respond(r,"invalid mode or permission denied"); return;
	}
	if(d->length!=~0ULL && ((f->mode&DMDIR) || d->length>0xFFFFFFFFULL ||
	   !hasperm(f,r->fid->uid,AWRITE))){
		respond(r,"invalid length or permission denied"); return;
	}
	if(d->name[0]){
		if(f==fs.tree->root || !validname(d->name) || !hasperm(f->parent,r->fid->uid,AWRITE)){
			respond(r,"invalid rename or permission denied"); return;
		}
		other=walkfile((incref(f->parent),f->parent),d->name);
		if(other && other!=f){ closefile(other); respond(r,"file exists"); return; }
		if(other) closefile(other);
	}
	blockio(&disk,o->oid,b,0);
	if(d->name[0]){
		dirchange(&disk,((Object*)f->parent->aux)->oid,o->oid,d->name);
		free(f->name); f->name=estrdup9p(d->name);
	}
	if(d->mode!=~0UL) f->mode=d->mode;
	if(d->length!=~0ULL){
		if(dataresize(&disk,b,f->length,d->length)<0){ respond(r,"image full"); return; }
		f->length=d->length;
	}
	f->mtime=time(0); f->qid.vers++; save(f,b);
	respond(r,nil);
}
/* The complete namespace is validated before publishing /srv. Each allocated
 * live object/overflow page must be reachable exactly once from root. */
static void
loadchildren(File *parent, int depth)
{
	uchar pagebuf[Block], b[Block];
	ulong page, child, mode, g;
	int i, pages=0;
	Object *o;
	File *f;
	if(depth>256) sysfatal("directory depth exceeds format limit 256");
	for(page=((Object*)parent->aux)->oid;page;page=get32(pagebuf+220)){
		if(++pages>disk.blocks) sysfatal("directory page cycle");
		if(page>=disk.blocks || !allocated(&disk,page) ||
		   (page!=((Object*)parent->aux)->oid && seen[page])) sysfatal("bad directory page");
		blockio(&disk,page,pagebuf,0);
		if(page!=((Object*)parent->aux)->oid){
			if(seen[page]++ || memcmp(pagebuf,"LBADENT2",8)) sysfatal("bad overflow page");
		}
		for(i=0;i<Slots;i++){
			child=get32(pagebuf+Head+i*Record);
			if(child==0) continue;
			if(child<=disk.root || child>=disk.blocks || !allocated(&disk,child) || seen[child]++)
				sysfatal("bad child OID");
			blockio(&disk,child,b,0); mode=get32(b+12); g=get32(b+224);
			if(memcmp(b,"LBAOBJ02",8) || get32(b+20) || (mode&~(DMDIR|0777)) ||
			   ((mode&DMDIR) && (get32(b+8) || get32(b+24) || get32(b+28))) ||
			   (!(mode&DMDIR) && get32(b+220)) ||
			   get32(b+216)!=((Object*)parent->aux)->oid || g<2 || g>=disk.generation ||
			   memchr(b+24,0,128)==nil || memchr(b+152,0,64)==nil ||
			   memchr(pagebuf+Head+i*Record+4,0,128)==nil ||
			   !validname((char*)pagebuf+Head+i*Record+4))
				sysfatal("malformed object %lud",child);
			if(!(mode&DMDIR)) datavalidate(&disk,b,seen);
			o=emalloc9p(sizeof *o); o->oid=child; o->generation=g;
			f=createfile(parent,(char*)pagebuf+Head+i*Record+4,(char*)b+152,mode,o);
			if(f==nil) sysfatal("duplicate image name");
			f->length=get32(b+8); f->mtime=get32(b+16);
			f->qid.path=((uvlong)g<<32)|child;
			if(mode&DMDIR) loadchildren(f,depth+1);
			closefile(f);
		}
	}
}
static void
metrics(Req *r)
{
	static uvlong reads, writes;
	if(r->ifcall.type==Twalk){
		lookups++; lookupreads+=disk.reads-reads; lookupwrites+=disk.writes-writes;
	}
	if(r->ifcall.type==Tread && r->fid && (r->fid->qid.type&QTDIR)){
		enumerations++; enumreads+=disk.reads-reads; enumwrites+=disk.writes-writes;
	}
	reads=disk.reads; writes=disk.writes;
}
static void
fsend(Srv*)
{
	if(instrument){
		fprint(2,"LBAFS-IO lookup requests=%llud reads=%llud writes=%llud readbytes=%llud writebytes=%llud\n",
			lookups,lookupreads,lookupwrites,lookupreads*Block,lookupwrites*Block);
		fprint(2,"LBAFS-IO enumeration requests=%llud reads=%llud writes=%llud readbytes=%llud writebytes=%llud\n",
			enumerations,enumreads,enumwrites,enumreads*Block,enumwrites*Block);
		fprint(2,"LBAFS-IO total reads=%llud writes=%llud allocations=%llud readbytes=%llud writebytes=%llud\n",
			disk.reads,disk.writes,disk.allocations,disk.reads*Block,disk.writes*Block);
		fprint(2,"LBAFS-IO external-payload reads=%llud writes=%llud readbytes=%llud writebytes=%llud\n",
			disk.payloadreads,disk.payloadwrites,disk.payloadreads*Block,disk.payloadwrites*Block);
	}
	close(disk.fd);
	fprint(2,"LBAFS-STOP\n");
}
void
main(int argc, char **argv)
{
	int format=0, partition=0;
	char *service="lbafs";
	ulong i;
	uchar b[Block];
	Object *o;
	File *f;
	ARGBEGIN{
	case 'i': instrument=1; break;
	case 'f': format=1; break;
	case 'D': partition=1; break;
	case 's': service=EARGF(sysfatal("missing service")); break;
	default: sysfatal("usage: lbafs [-ifD] [-s service] disposable-image-or-partition");
	}ARGEND
	if(argc!=1) sysfatal("usage: lbafs [-ifD] [-s service] disposable-image-or-partition");
	owner=getuser(); diskopen(&disk,argv[0],format,partition);
	fs.tree=alloctree(owner,owner,DMDIR|0700,destroy);
	f=fs.tree->root; o=emalloc9p(sizeof *o); o->oid=disk.root; o->generation=1;
	f->aux=o; f->qid.path=((uvlong)1<<32)|disk.root;
	blockio(&disk,disk.root,b,0);
	if(format) save(f,b);
	else if(get32(b+8) || get32(b+12)!=(DMDIR|0700) || get32(b+216)!=disk.root || get32(b+224)!=1 || get32(b+20) || get32(b+24) || get32(b+28))
		sysfatal("malformed root");
	seen=mallocz(disk.blocks,1);
	if(seen==nil) sysfatal("reachability allocation: %r");
	for(i=0;i<=disk.root;i++) seen[i]=1;
	loadchildren(f,0);
	/* Only tombstoned, unreferenced objects may be reclaimed on clean reopen. */
	for(i=disk.root+1;i<disk.blocks;i++) if(allocated(&disk,i) && !seen[i]){
		blockio(&disk,i,b,0);
		if(!memcmp(b,"LBAOBJ02",8) && get32(b+20)){
			if(!(get32(b+12)&DMDIR)) datafree(&disk,b);
			dirfree(&disk,i);
		}
	}
	for(i=disk.root+1;i<disk.blocks;i++) if(allocated(&disk,i) && !seen[i])
		sysfatal("unreachable allocation");
	fs.attach=fsattach; fs.create=fscreate; fs.open=fsopen;
	fs.read=fsread; fs.write=fswrite; fs.remove=fsremove; fs.wstat=fswstat;
	fs.destroyreq=metrics; fs.end=fsend;
	postmountsrv(&fs,service,nil,0);
	exits(nil);
}
