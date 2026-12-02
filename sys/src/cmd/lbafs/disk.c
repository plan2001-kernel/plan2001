#include <u.h>
#include <libc.h>
#include "disk.h"

ulong
get32(uchar *p)
{
	return p[0] | (ulong)p[1]<<8 | (ulong)p[2]<<16 | (ulong)p[3]<<24;
}
void
put32(uchar *p, ulong n)
{
	p[0]=n; p[1]=n>>8; p[2]=n>>16; p[3]=n>>24;
}
void
blockio(Disk *d, ulong oid, uchar *b, int writing)
{
	long n;
	if(oid >= d->blocks) sysfatal("block out of range");
	if(writing){ d->writes++; n=pwrite(d->fd,b,Block,(vlong)oid*Block); }
	else { d->reads++; n=pread(d->fd,b,Block,(vlong)oid*Block); }
	if(n != Block) sysfatal("image I/O at %lud: %r",oid);
}
int
allocated(Disk *d, ulong oid)
{
	return (d->bitmap[oid/8] >> (oid%8)) & 1;
}
void
setallocated(Disk *d, ulong oid, int yes)
{
	if(yes) d->bitmap[oid/8] |= 1<<(oid%8);
	else d->bitmap[oid/8] &= ~(1<<(oid%8));
}
void
bitmapwrite(Disk *d)
{
	blockio(d,1,d->bitmap,1);
}
void
diskopen(Disk *d, char *path, int format)
{
	Dir *st;
	uchar b[Block];
	/* Regular files only; mkfs never creates or truncates its argument. */
	if((st=dirstat(path)) == nil) sysfatal("stat image: %r");
	if(st->type != 'M' || (st->mode&DMDIR) || st->length%Block ||
	   st->length < 4*Block || st->length > (vlong)Maxblocks*Block)
		sysfatal("need disposable regular image, 4..32768 complete blocks");
	d->blocks=st->length/Block;
	free(st);
	if((d->fd=open(path,ORDWR|OCEXEC)) < 0) sysfatal("open image: %r");
	if(format){
		memset(b,0,Block); memmove(b,"LBAFS002",8);
		put32(b+8,2); put32(b+16,2); put32(b+12,d->blocks); blockio(d,0,b,1);
		memset(d->bitmap,0,Block);
		setallocated(d,0,1); setallocated(d,1,1); setallocated(d,2,1);
		bitmapwrite(d);
		memset(b,0,Block); memmove(b,"LBAOBJ02",8); put32(b+12,DMDIR|0700);
		put32(b+216,2); put32(b+224,1); blockio(d,2,b,1);
		d->generation=2;
	}else{
		blockio(d,0,b,0);
		if(memcmp(b,"LBAFS002",8) || get32(b+8)!=2 || get32(b+12)!=d->blocks)
			sysfatal("foreign or malformed image");
		d->generation=get32(b+16);
		if(d->generation<2) sysfatal("bad generation");
		blockio(d,1,d->bitmap,0); blockio(d,2,b,0);
		if(!allocated(d,0)||!allocated(d,1)||!allocated(d,2)||memcmp(b,"LBAOBJ02",8))
			sysfatal("malformed root/bitmap");
	}
}

ulong
allocblock(Disk *d)
{
	ulong i;
	for(i=3;i<d->blocks;i++) if(!allocated(d,i)){
		setallocated(d,i,1); bitmapwrite(d); return i;
	}
	return 0;
}
ulong
newgeneration(Disk *d)
{
	uchar b[Block];
	ulong g;
	if(d->generation == 0xFFFFFFFFUL) return 0;
	g=d->generation++;
	blockio(d,0,b,0); put32(b+16,d->generation); blockio(d,0,b,1);
	return g;
}
/* Caller has already checked name uniqueness in the RAM directory cache. */
int
dirinsert(Disk *d, ulong dir, ulong child, char *name)
{
	uchar b[Block], fresh[Block];
	ulong page, next;
	int i;
	for(page=dir;;page=next){
		blockio(d,page,b,0);
		for(i=0;i<Slots;i++) if(get32(b+Head+i*Record)==0){
			put32(b+Head+i*Record,child);
			strecpy((char*)b+Head+i*Record+4,(char*)b+Head+(i+1)*Record,name);
			blockio(d,page,b,1); return 0;
		}
		next=get32(b+220);
		if(next==0){
			if((next=allocblock(d))==0) return -1;
			memset(fresh,0,Block); memmove(fresh,"LBADENT2",8);
			blockio(d,next,fresh,1);
			put32(b+220,next); blockio(d,page,b,1);
		}
	}
}
void
dirchange(Disk *d, ulong dir, ulong child, char *name)
{
	uchar b[Block];
	ulong page;
	int i;
	for(page=dir;page;page=get32(b+220)){
		blockio(d,page,b,0);
		for(i=0;i<Slots;i++) if(get32(b+Head+i*Record)==child){
			memset(b+Head+i*Record,0,Record);
			if(name){
				put32(b+Head+i*Record,child);
				strecpy((char*)b+Head+i*Record+4,(char*)b+Head+(i+1)*Record,name);
			}
			blockio(d,page,b,1); return;
		}
	}
	sysfatal("missing directory record");
}
void
dirfree(Disk *d, ulong oid)
{
	uchar b[Block];
	ulong next;
	do{
		blockio(d,oid,b,0); next=get32(b+220);
		setallocated(d,oid,0); oid=next;
	}while(oid);
	bitmapwrite(d);
}
