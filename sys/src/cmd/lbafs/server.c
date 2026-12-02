#include <u.h>
#include <libc.h>
#include <auth.h>
#include <fcall.h>
#include <thread.h>
#include <9p.h>
#include "disk.h"

typedef struct Object Object;
struct Object { ulong oid; int removed; };
static Disk disk;
static Srv fs;
static char *owner;
static uvlong identity=3;

static void
save(File *f, uchar *b)
{
	Object *o=f->aux;
	memmove(b,"LBAFILE1",8);
	put32(b+8,f->length); put32(b+12,f->mode); put32(b+16,f->mtime);
	put32(b+20,o->removed);
	memset(b+24,0,192);
	strecpy((char*)b+24,(char*)b+152,f->name);
	strecpy((char*)b+152,(char*)b+216,f->uid);
	blockio(&disk,o->oid,b,1);
}
static void
destroy(File *f)
{
	Object *o=f->aux;
	if(o == nil) return;
	if(o->removed){ setallocated(&disk,o->oid,0); bitmapwrite(&disk); }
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
	ulong i;
	File *f;
	Object *o;
	uchar b[Block];
	if((r->ifcall.mode&ORCLOSE) || r->ifcall.perm & ~0777 || strlen(r->ifcall.name)>127 ||
	   !r->ifcall.name[0] || strchr(r->ifcall.name,'/') ||
	   strcmp(r->ifcall.name,".")==0 || strcmp(r->ifcall.name,"..")==0){
		respond(r,"only small regular files supported"); return;
	}
	for(i=3;i<disk.blocks;i++) if(!allocated(&disk,i)) break;
	if(i==disk.blocks){ respond(r,"image full"); return; }
	o=emalloc9p(sizeof *o); o->oid=i; o->removed=0;
	f=createfile(r->fid->file,r->ifcall.name,r->fid->uid,r->ifcall.perm,o);
	if(f==nil){ free(o); respond(r,"file exists"); return; }
	f->qid.path=identity++;
	memset(b,0,Block); save(f,b);
	setallocated(&disk,i,1); bitmapwrite(&disk);
	closefile(r->fid->file); r->fid->file=f;
	r->ofcall.qid=f->qid;
	respond(r,nil);
}
static void
fsopen(Req *r)
{
	uchar b[Block];
	File *f=r->fid->file;
	if(r->ifcall.mode&ORCLOSE){ respond(r,"remove-on-close unsupported"); return; }
	if((r->ifcall.mode&OTRUNC) && !(f->mode&DMDIR)){
		memset(b,0,Block); f->length=0; f->mtime=time(0); f->qid.vers++; save(f,b);
	}
	respond(r,nil);
}
static void
fsread(Req *r)
{
	uchar b[Block];
	File *f=r->fid->file;
	Object *o=f->aux;
	blockio(&disk,o->oid,b,0);
	readbuf(r,b+Head,f->length);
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
	if(off<0 || off>Capacity || n>Capacity-off){ respond(r,"small file capacity exceeded"); return; }
	blockio(&disk,o->oid,b,0);
	memmove(b+Head+off,r->ifcall.data,n);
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
	if(o==nil){ respond(r,"cannot remove root"); return; }
	blockio(&disk,o->oid,b,0); o->removed=1; save(f,b);
	respond(r,nil);
}
void
main(int argc, char **argv)
{
	int format=0;
	char *service="lbafs";
	ulong i;
	uchar b[Block];
	Object *o;
	File *f;
	ARGBEGIN{
	case 'f': format=1; break;
	case 's': service=EARGF(sysfatal("missing service")); break;
	default: sysfatal("usage: lbafs [-f] [-s service] disposable-image");
	}ARGEND
	if(argc!=1) sysfatal("usage: lbafs [-f] [-s service] disposable-image");
	owner=getuser(); diskopen(&disk,argv[0],format);
	fs.tree=alloctree(owner,owner,DMDIR|0700,destroy);
	fs.tree->root->qid.path=2;
	for(i=3;i<disk.blocks;i++){
		if(!allocated(&disk,i)) continue;
		blockio(&disk,i,b,0);
		if(memcmp(b,"LBAFILE1",8) || get32(b+8)>Capacity ||
		   get32(b+12)&~0777 || memchr(b+24,0,128)==nil ||
		   memchr(b+152,0,64)==nil || !b[24] || strchr((char*)b+24,'/') ||
		   strcmp((char*)b+24,".")==0 || strcmp((char*)b+24,"..")==0)
			sysfatal("malformed object %lud",i);
		if(get32(b+20)) { setallocated(&disk,i,0); continue; }
		o=emalloc9p(sizeof *o); o->oid=i; o->removed=0;
		f=createfile(fs.tree->root,(char*)b+24,(char*)b+152,get32(b+12),o);
		if(f==nil) sysfatal("duplicate image name");
		f->length=get32(b+8); f->mtime=get32(b+16); f->qid.path=identity++;
		closefile(f);
	}
	bitmapwrite(&disk);
	fs.attach=fsattach; fs.create=fscreate; fs.open=fsopen;
	fs.read=fsread; fs.write=fswrite; fs.remove=fsremove;
	postmountsrv(&fs,service,nil,0);
	exits(nil);
}
