#include <u.h>
#include <libc.h>

enum { Block=4096, Capacity=3840, Chunk=16384 };

static uchar buf[Chunk], check[Chunk];
static void must(int, char*);

static int
bits(uchar v)
{
	int n=0;
	for(;v;v>>=1) n+=v&1;
	return n;
}

static uvlong
allocatedcount(char *image)
{
	int fd, i;
	uvlong count=0;
	fd=open(image,OREAD); must(fd>=0,"open image bitmap");
	must(pread(fd,buf,Block,Block)==Block,"read image bitmap");
	for(i=0;i<Block;i++) count+=bits(buf[i]);
	close(fd);
	return count;
}

static void
must(int yes, char *what)
{
	if(!yes) sysfatal("large test: %s: %r",what);
}

static uchar
pattern(ulong off)
{
	return (off*37 + (off>>9)*11 + 73)&255;
}

static void
fill(ulong off, int n)
{
	int i;
	for(i=0;i<n;i++) buf[i]=pattern(off+i);
}

static void
writeall(char *path, ulong size)
{
	int fd, n;
	ulong off;
	fd=create(path,ORDWR,0600); must(fd>=0,"create pattern");
	for(off=0;off<size;off+=n){
		n=size-off; if(n>Chunk) n=Chunk;
		fill(off,n);
		must(pwrite(fd,buf,n,off)==n,"write pattern");
	}
	close(fd);
}

static void
verify(char *path, ulong size)
{
	Dir *d;
	int fd, n, i;
	ulong off;
	d=dirstat(path); must(d!=nil && d->length==size,"pattern length"); free(d);
	fd=open(path,OREAD); must(fd>=0,"open pattern");
	for(off=0;off<size;off+=n){
		n=size-off; if(n>Chunk) n=Chunk;
		must(pread(fd,check,n,off)==n,"read pattern");
		for(i=0;i<n;i++) must(check[i]==pattern(off+i),"pattern content");
	}
	close(fd);
}

static void
resize(char *path, uvlong size)
{
	Dir d;
	nulldir(&d); d.length=size;
	must(dirwstat(path,&d)>=0,"resize");
}

static uvlong
qid(char *path)
{
	Dir *d;
	uvlong q;
	d=dirstat(path); must(d!=nil,"stat qid"); q=d->qid.path; free(d);
	return q;
}

static void
exercise(char *mount, char *image)
{
	char path[256];
	ulong sizes[]={Capacity-1,Capacity,Capacity+1,Block,4*Block,1024*1024,16*1024*1024};
	uvlong before, after, oldqid, newqid;
	int i, fd, n, freed;
	for(i=0;i<nelem(sizes);i++){
		snprint(path,sizeof path,"%s/f%d",mount,i);
		writeall(path,sizes[i]); verify(path,sizes[i]);
	}
	snprint(path,sizeof path,"%s/random",mount);
	fd=create(path,ORDWR,0600); must(fd>=0,"random create");
	oldqid=qid(path);
	for(i=0;i<1000;i++){
		ulong off=(i*104729UL)%(16*1024*1024);
		fill(off,97);
		must(pwrite(fd,buf,97,off)==97,"random write");
		must(pread(fd,check,97,off)==97 && memcmp(buf,check,97)==0,"random read");
	}
	close(fd);
	must(qid(path)==oldqid,"OID changed during growth");
	before=allocatedcount(image);
	resize(path,Block+17); must(qid(path)==oldqid,"OID changed on truncate");
	resize(path,Capacity); must(qid(path)==oldqid,"OID changed on inline transition");
	after=allocatedcount(image);
	must(before>after+100,"truncation did not reclaim data blocks");
	resize(path,16*1024*1024); must(qid(path)==oldqid,"OID changed on sparse growth");
	fd=open(path,OREAD); must(fd>=0,"open sparse");
	must(pread(fd,check,Chunk,8*1024*1024)==Chunk,"read hole");
	for(i=0;i<Chunk;i++) must(check[i]==0,"hole not zero");
	close(fd);
	/* The bitmap must account for holes without reserving their data blocks. */
	before=allocatedcount(image);
	snprint(path,sizeof path,"%s/sparse",mount);
	fd=create(path,ORDWR,0600); must(fd>=0,"create sparse");
	buf[0]=91;
	must(pwrite(fd,buf,1,16*1024*1024-1)==1,"sparse write");
	must(pread(fd,check,1,16*1024*1024-1)==1 && check[0]==91,"sparse tail");
	must(pread(fd,check,Chunk,1024*1024)==Chunk,"sparse hole read");
	for(i=0;i<Chunk;i++) must(check[i]==0,"sparse hole content");
	close(fd);
	after=allocatedcount(image);
	must(after-before<=4,"sparse file allocated holes");
	snprint(path,sizeof path,"%s/reuse",mount);
	writeall(path,Block); oldqid=qid(path);
	must(remove(path)>=0,"remove file");
	/* lib9p writes Rremove before its final File reference is released. */
	freed=0;
	for(i=0;i<100 && !freed;i++){
		fd=open(image,OREAD); must(fd>=0,"reuse bitmap open");
		must(pread(fd,check,1,Block+((oldqid&0xFFFFFFFFULL)/8))==1,"reuse bitmap read");
		close(fd);
		freed=!(check[0] & (1<<((oldqid&0xFFFFFFFFULL)%8)));
		if(!freed) sleep(10);
	}
	must(freed,"removed object was not reclaimed");
	writeall(path,Block); newqid=qid(path);
	must((newqid&0xFFFFFFFFULL)==(oldqid&0xFFFFFFFFULL) && newqid!=oldqid,
		"stale Qid or block not reused");
	print("LBAFS-LARGE-EXERCISE-PASS\n");
}

static void
restart(char *mount)
{
	char path[256];
	ulong sizes[]={Capacity-1,Capacity,Capacity+1,Block,4*Block,1024*1024,16*1024*1024};
	int i, fd;
	for(i=0;i<nelem(sizes);i++){
		snprint(path,sizeof path,"%s/f%d",mount,i);
		verify(path,sizes[i]);
	}
	snprint(path,sizeof path,"%s/sparse",mount);
	fd=open(path,OREAD); must(fd>=0,"restart sparse open");
	must(pread(fd,check,Chunk,8*1024*1024)==Chunk,"restart hole read");
	for(i=0;i<Chunk;i++) must(check[i]==0,"restart hole content");
	must(pread(fd,check,1,16*1024*1024-1)==1 && check[0]==91,"restart sparse tail");
	close(fd);
	print("LBAFS-LARGE-RESTART-PASS\n");
}

static void
space(char *mount)
{
	char path[256];
	int fd, i, failed=0;
	snprint(path,sizeof path,"%s/full",mount);
	fd=create(path,ORDWR,0600); must(fd>=0,"space create");
	memset(buf,47,Block);
	for(i=0;i<100;i++) if(pwrite(fd,buf,Block,(vlong)i*Block)!=Block){ failed=1; break; }
	must(failed,"ENOSPC missing");
	must(pread(fd,check,Block,0)==Block && memcmp(buf,check,Block)==0,"ENOSPC damaged data");
	close(fd);
	print("LBAFS-LARGE-ENOSPC-PASS\n");
}

static void
big(char *mount, char *image)
{
	char path[256];
	ulong size=129*1024*1024;
	int fd;
	snprint(path,sizeof path,"%s/big",mount);
	writeall(path,size);
	fd=open(path,OREAD); must(fd>=0,"big open");
	must(pread(fd,check,Chunk,size-Chunk)==Chunk,"big tail read");
	fill(size-Chunk,Chunk);
	must(memcmp(buf,check,Chunk)==0,"big tail content");
	close(fd);
	fd=open(image,OREAD); must(fd>=0,"big bitmap open");
	must(pread(fd,check,Block,2*Block)==Block,"second bitmap read");
	must((check[0]&~1)!=0,"second bitmap unused");
	close(fd);
	print("LBAFS-LARGE-BITMAP-PASS\n");
}

void
main(int argc, char **argv)
{
	int fd;
	uchar b[4];
	if(argc==4 && !strcmp(argv[1],"exercise")) exercise(argv[2],argv[3]);
	else if(argc==3 && !strcmp(argv[1],"restart")) restart(argv[2]);
	else if(argc==3 && !strcmp(argv[1],"space")) space(argv[2]);
	else if(argc==4 && !strcmp(argv[1],"big")) big(argv[2],argv[3]);
	else if(argc==3 && !strcmp(argv[1],"corrupt")){
		fd=open(argv[2],ORDWR); must(fd>=0,"open corrupt image");
		/* First child OID is 3 on a single-bitmap volume. */
		b[0]=1; b[1]=b[2]=b[3]=0;
		must(pwrite(fd,b,4,3*Block+24)==4,"corrupt map pointer");
		must(pwrite(fd,b,4,3*Block+28)==4,"set external flag");
		b[0]=0; b[1]=16;
		must(pwrite(fd,b,4,3*Block+8)==4,"set external length");
		close(fd);
		print("LBAFS-LARGE-CORRUPT-PASS\n");
	}else sysfatal("usage: large-test exercise mount image | restart mount | space mount | big mount image | corrupt image");
	exits(nil);
}
