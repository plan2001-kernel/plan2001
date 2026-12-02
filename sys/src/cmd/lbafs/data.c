#include <u.h>
#include <libc.h>
#include "disk.h"

/* Inline payload shares an object block with metadata; count external data
 * separately so neither a mixed object nor an index is counted as payload. */
static void
payloadio(Disk *d, ulong oid, uchar *b, int writing)
{
	blockio(d,oid,b,writing);
	if(writing) d->payloadwrites++;
	else d->payloadreads++;
}

/* Two indexed reads locate any data block, independent of file offset. */
static ulong
mapped(Disk *d, uchar *obj, ulong index)
{
	uchar root[Block], leaf[Block];
	ulong p;
	if((p=get32(obj+24))==0) return 0;
	blockio(d,p,root,0);
	if((p=get32(root+4*(index/1024)))==0) return 0;
	blockio(d,p,leaf,0);
	return get32(leaf+4*(index%1024));
}

void
dataread(Disk *d, uchar *obj, uvlong off, uchar *dst, ulong n)
{
	uchar block[Block];
	ulong index, within, take, p;
	if(!get32(obj+28)){
		memmove(dst,obj+Head+off,n);
		return;
	}
	while(n){
		index=off/Block; within=off%Block;
		take=Block-within; if(take>n) take=n;
		p=mapped(d,obj,index);
		if(p){ payloadio(d,p,block,0); memmove(dst,block+within,take); }
		else memset(dst,0,take);
		dst+=take; off+=take; n-=take;
	}
}

static ulong
install(Disk *d, uchar *obj, ulong index)
{
	uchar root[Block], leaf[Block], zero[Block];
	ulong rp, lp, p;
	memset(zero,0,Block);
	rp=get32(obj+24);
	if(!rp){
		rp=allocblock(d); blockio(d,rp,zero,1); put32(obj+24,rp);
		memmove(root,zero,Block);
	}else blockio(d,rp,root,0);
	lp=get32(root+4*(index/1024));
	if(!lp){
		lp=allocblock(d); blockio(d,lp,zero,1);
		put32(root+4*(index/1024),lp); blockio(d,rp,root,1);
		memmove(leaf,zero,Block);
	}else blockio(d,lp,leaf,0);
	p=get32(leaf+4*(index%1024));
	if(!p){
		p=allocblock(d); payloadio(d,p,zero,1);
		put32(leaf+4*(index%1024),p); blockio(d,lp,leaf,1);
	}
	return p;
}

/* Count all allocations before changing the file, so ENOSPC is harmless. */
static ulong
needed(Disk *d, uchar *obj, ulong first, ulong last)
{
	uchar root[Block], leaf[Block];
	ulong rp, lp, i, group, n=0;
	rp=get32(obj+24);
	if(!rp) n++;
	else blockio(d,rp,root,0);
	for(group=first/1024;group<=last/1024;group++){
		lp=rp ? get32(root+4*group) : 0;
		if(!lp) n++;
		else blockio(d,lp,leaf,0);
		for(i=first>group*1024 ? first : group*1024;
		    i<=last && i<(group+1)*1024;i++)
			if(!lp || !get32(leaf+4*(i%1024))) n++;
	}
	return n;
}

int
datawrite(Disk *d, uchar *obj, uvlong off, uchar *src, ulong n, ulong oldlen)
{
	uchar block[Block];
	ulong index, within, take, p, extra;
	if(n==0) return 0;
	if(!get32(obj+28) && off+n<=Capacity){
		memmove(obj+Head+off,src,n); return 0;
	}
	/* On conversion, retain the inline prefix in data block zero. */
	extra=0;
	if(!get32(obj+28) && oldlen && off>=Block)
		extra=off/Block>=1024 ? 2 : 1;
	if(needed(d,obj,off/Block,(off+n-1)/Block)+extra>d->free) return -1;
	if(!get32(obj+28)){
		if(oldlen){
			memset(block,0,Block); memmove(block,obj+Head,oldlen);
			p=install(d,obj,0); payloadio(d,p,block,1);
		}
		put32(obj+28,1);
	}
	while(n){
		index=off/Block; within=off%Block;
		take=Block-within; if(take>n) take=n;
		p=install(d,obj,index);
		payloadio(d,p,block,0);
		memmove(block+within,src,take); payloadio(d,p,block,1);
		off+=take; src+=take; n-=take;
	}
	return 0;
}

void
datafree(Disk *d, uchar *obj)
{
	uchar root[Block], leaf[Block];
	ulong rp, lp, p, i, j;
	rp=get32(obj+24);
	if(!rp) return;
	blockio(d,rp,root,0);
	for(i=0;i<1024;i++) if((lp=get32(root+4*i))!=0){
		blockio(d,lp,leaf,0);
		for(j=0;j<1024;j++) if((p=get32(leaf+4*j))!=0) freeblock(d,p);
		freeblock(d,lp);
	}
	freeblock(d,rp); put32(obj+24,0);
}

int
dataresize(Disk *d, uchar *obj, ulong oldlen, ulong newlen)
{
	uchar root[Block], leaf[Block], block[Block], inlinebuf[Capacity];
	ulong rp, lp, p, i, j, first;
	if(!get32(obj+28)){
		if(newlen<=Capacity){
			if(newlen>oldlen) memset(obj+Head+oldlen,0,newlen-oldlen);
			else memset(obj+Head+newlen,0,Capacity-newlen);
			return 0;
		}
		if(oldlen){
			if(needed(d,obj,0,0)>d->free) return -1;
			memset(block,0,Block); memmove(block,obj+Head,oldlen);
			p=install(d,obj,0); payloadio(d,p,block,1);
		}
		put32(obj+28,1); return 0;
	}
	if(newlen>=oldlen) return 0;
	if(newlen<=Capacity){
		memset(inlinebuf,0,Capacity);
		dataread(d,obj,0,inlinebuf,newlen);
		datafree(d,obj); put32(obj+28,0);
		memset(obj+Head,0,Capacity); memmove(obj+Head,inlinebuf,newlen);
		return 0;
	}
	rp=get32(obj+24);
	if(!rp) return 0;
	blockio(d,rp,root,0);
	first=(newlen+Block-1)/Block;
	for(i=first/1024;i<1024;i++) if((lp=get32(root+4*i))!=0){
		blockio(d,lp,leaf,0);
		for(j=(i==first/1024 ? first%1024 : 0);j<1024;j++)
			if((p=get32(leaf+4*j))!=0){ freeblock(d,p); put32(leaf+4*j,0); }
		for(j=0;j<1024 && get32(leaf+4*j)==0;j++);
		if(j==1024){ freeblock(d,lp); put32(root+4*i,0); }
		else blockio(d,lp,leaf,1);
	}
	if(newlen%Block && (p=mapped(d,obj,newlen/Block))!=0){
		payloadio(d,p,block,0); memset(block+newlen%Block,0,Block-newlen%Block);
		payloadio(d,p,block,1);
	}
	for(i=0;i<1024 && get32(root+4*i)==0;i++);
	if(i==1024){ freeblock(d,rp); put32(obj+24,0); }
	else blockio(d,rp,root,1);
	return 0;
}

void
datavalidate(Disk *d, uchar *obj, uchar *seen)
{
	uchar root[Block], leaf[Block];
	ulong rp, lp, p, i, j, length;
	length=get32(obj+8); rp=get32(obj+24);
	if(get32(obj+28)>1 || (!get32(obj+28) && (rp || length>Capacity)) ||
	   (get32(obj+28) && length<=Capacity))
		sysfatal("bad file map flag");
	if(!rp) return;
	if(rp<=d->root || rp>=d->blocks || !allocated(d,rp) || seen[rp]++) sysfatal("bad file map root");
	blockio(d,rp,root,0);
	for(i=0;i<1024;i++) if((lp=get32(root+4*i))!=0){
		if(lp<=d->root || lp>=d->blocks || !allocated(d,lp) || seen[lp]++) sysfatal("bad file map leaf");
		blockio(d,lp,leaf,0);
		for(j=0;j<1024;j++) if((p=get32(leaf+4*j))!=0){
			if(p<=d->root || p>=d->blocks || !allocated(d,p) || seen[p]++ ||
			   (uvlong)(i*1024+j)*Block>=length) sysfatal("bad file data pointer");
		}
	}
}
