#include <u.h>
#include <libc.h>
#include "lat.h"

/* The filename, byte pattern and permutation are from the native #88 baseline. */
enum { Maxsize=16384, Large=16*1024*1024, Piece=4096, Pieces=24 };
static uchar body[Maxsize+1], buf[Maxsize+1];
static Lat lat;

static void
must(int ok, char *op, char *path)
{
	if(!ok)
		sysfatal("%s %s: %r", op, path);
}

static void
pattern(int k, int start, int size, int version)
{
	int j;

	for(j=0; j<size; j++)
		body[j]=(k*19+(k>>8)+(start+j)*7+version*43)&255;
}

/* Per-operaation p50/p99/max tulee syklilaskurista, vaiheen kesto nsec():stä. */
static void
emit(char *op, int n, uvlong bytes, vlong t, long *cpu)
{
	long end[4];
	uvlong p[3];

	t=nsec()-t;
	times(end);
	latreport(&lat,p);
	print("BENCH,%s,%d,%llud,%lld,%ld,%ld,%llud,%llud,%llud\n",
		op,n,bytes,t,end[0]-cpu[0],end[1]-cpu[1],p[0],p[1],p[2]);
}

/* Yksi 9P-vaihto (Tstat avoimelle fidille) tai polkuhaku
 * (Twalk+Tstat+Tclunk) ilman tiedostodatan siirtoa. */
static void
rtt(char *op, int n)
{
	int i, fd;
	Dir *d;
	vlong start;
	long cpu[4];

	fd=open("00000000",OREAD);
	must(fd>=0,"open","00000000");
	times(cpu);
	start=nsec();
	for(i=0; i<n; i++){
		latbegin(&lat);
		d=!strcmp(op,"fstat-rtt") ? dirfstat(fd) : dirstat("00000000");
		must(d!=nil,op,"00000000");
		free(d);
		latend(&lat);
	}
	emit(op,n,0,start,cpu);
	close(fd);
}

static void
small(char *op, int n, int size)
{
	char path[32];
	int i, k, fd, *order, tmp;
	Dir *entries, *d;
	vlong start;
	long cpu[4];
	uvlong bytes;

	order=malloc(n*sizeof(int));
	must(order!=nil,"allocate","permutation");
	for(i=0; i<n; i++)
		order[i]=i;
	srand(2001);
	for(i=n-1; i>0; i--){
		k=nrand(i+1);
		tmp=order[k];
		order[k]=order[i];
		order[i]=tmp;
	}
	times(cpu);
	start=nsec();
	bytes=0;
	if(!strcmp(op,"list")){
		fd=open(".",OREAD);
		must(fd>=0 && dirreadall(fd,&entries)==n,"list",".");
		free(entries);
		must(close(fd)==0,"close",".");
	}else for(i=0; i<n; i++){
		k=!strcmp(op,"random-read") ? order[i] : i;
		snprint(path,sizeof path,"%08d",k);
		latbegin(&lat);
		if(!strcmp(op,"stat")){
			d=dirstat(path);
			must(d!=nil && d->length==size,"stat",path);
			free(d);
			latend(&lat);
			continue;
		}
		if(!strcmp(op,"remove")){
			must(remove(path)==0,"remove",path);
			latend(&lat);
			continue;
		}
		if(!strcmp(op,"create")){
			pattern(k,0,size,0);
			fd=create(path,OWRITE|OEXCL,0660);
			must(fd>=0 && write(fd,body,size)==size,"create/write",path);
			bytes+=size;
		}else if(!strcmp(op,"overwrite")){
			pattern(k,0,size,1);
			fd=open(path,OWRITE);
			must(fd>=0 && pwrite(fd,body,size,0)==size,"overwrite",path);
			bytes+=size;
		}else if(!strcmp(op,"append")){
			pattern(k,size,1,1);
			fd=open(path,OWRITE);
			must(fd>=0 && pwrite(fd,body,1,size)==1,"write at EOF",path);
			bytes++;
		}else if(!strcmp(op,"verify-updated")){
			pattern(k,0,size+1,1);
			fd=open(path,OREAD);
			must(fd>=0 && readn(fd,buf,size+1)==size+1 &&
				memcmp(buf,body,size+1)==0 && read(fd,buf,1)==0,"verify updated",path);
			bytes+=size+1;
		}else if(!strcmp(op,"random-read") || !strcmp(op,"sequential-read")){
			pattern(k,0,size,0);
			fd=open(path,OREAD);
			must(fd>=0 && readn(fd,buf,size+1)==size &&
				memcmp(buf,body,size)==0,"read/verify",path);
			bytes+=size;
		}else
			sysfatal("unknown phase %s",op);
		must(close(fd)==0,"close",path);
		latend(&lat);
	}
	emit(op,n,bytes,start,cpu);
	free(order);
}

/* Distinct seeded offsets include the last block so EOF is deterministic. */
static void
large(char *op, int dense)
{
	int i, j, fd, k, offset[Pieces], used[Large/Piece];
	vlong start;
	long cpu[4];
	uvlong bytes;
	char *path=dense ? "dense" : "sparse";
	int createfile, writing, random;

	memset(used,0,sizeof used);
	srand(2001);
	offset[0]=Large-Piece;
	used[Large/Piece-1]=1;
	for(i=1; i<Pieces; i++){
		do
			k=nrand(Large/Piece);
		while(used[k]);
		used[k]=1;
		offset[i]=k*Piece;
	}
	createfile=!strcmp(op,"dense-fill") || !strcmp(op,"sparse-write");
	writing=createfile || !strcmp(op,"dense-overwrite");
	random=!strcmp(op,"dense-random") || !strcmp(op,"sparse-random");
	times(cpu);
	start=nsec();
	bytes=0;
	fd=createfile ? create(path,OWRITE|OEXCL,0660) :
		open(path,writing ? OWRITE : OREAD);
	must(fd>=0,"open extent fixture",path);
	if(!strcmp(op,"dense-fill")){
		for(j=0; j<Large/Piece; j++){
			pattern(j,0,Piece,0);
			latbegin(&lat);
			must(write(fd,body,Piece)==Piece,"write",path);
			latend(&lat);
			bytes+=Piece;
		}
	}else if(writing || random){
		for(i=0; i<Pieces; i++){
			k=offset[writing ? i : Pieces-1-i];
			pattern(k/Piece,0,Piece,dense);
			latbegin(&lat);
			if(writing)
				must(pwrite(fd,body,Piece,k)==Piece,"pwrite",path);
			else
				must(pread(fd,buf,Piece,k)==Piece &&
					memcmp(buf,body,Piece)==0,"pread",path);
			latend(&lat);
			bytes+=Piece;
		}
	}else{
		for(j=0; j<Large/Piece; j++){
			if(used[j] || dense)
				pattern(j,0,Piece,dense && used[j]);
			else
				memset(body,0,Piece);
			latbegin(&lat);
			must(readn(fd,buf,Piece)==Piece &&
				memcmp(buf,body,Piece)==0,"verify extent or hole",path);
			latend(&lat);
			bytes+=Piece;
		}
	}
	if(!writing)
		must(pread(fd,buf,1,Large)==0,"EOF",path);
	must(close(fd)==0,"close",path);
	emit(op,bytes/Piece,bytes,start,cpu);
}

/* Count allocated bits in the v3 bitmap on the known 1 GiB fixture. */
static void
space(char *path)
{
	int fd, i, j, count;

	fd=open(path,OREAD);
	must(fd>=0 && pread(fd,buf,Piece,0)==Piece &&
		memcmp(buf,"LBAFS003",8)==0,"read v3 superblock",path);
	count=0;
	for(i=1; i<=8; i++){
		must(pread(fd,buf,Piece,(vlong)i*Piece)==Piece,"read bitmap",path);
		for(j=0; j<Piece; j++)
			for(; buf[j]; buf[j] &= buf[j]-1)
				count++;
	}
	close(fd);
	print("allocated-blocks=%d block-bytes=%d\n",count,Piece);
}

/* CWFS commands and their replies share one service pipe. */
static void
console(char *path, char *cmd, char *marker)
{
	char line[1024], c;
	int fd, n=0;

	fd=open(path,ORDWR);
	must(fd>=0 && fprint(fd,"%s\n",cmd)>0,"command",path);
	while(read(fd,&c,1)==1){
		if(c=='\n'){
			line[n]=0;
			print("%s\n",line);
			if(strstr(line,marker)!=nil){
				close(fd);
				return;
			}
			n=0;
		}else if(n<sizeof line-1)
			line[n++]=c;
	}
	sysfatal("console reply missing %s: %r",marker);
}

void
main(int argc, char **argv)
{
	Dir *d;
	int n, size;

	if(argc==5 && !strcmp(argv[1],"console")){
		console(argv[2],argv[3],argv[4]);
		exits(nil);
	}
	if(argc==3 && !strcmp(argv[1],"guard")){
		d=dirstat(argv[2]);
		must(d!=nil && d->type=='S' && !(d->mode&DMDIR) &&
			d->length==1ULL<<30,"expected a 1 GiB devsd data partition",argv[2]);
		free(d);
		exits(nil);
	}
	if(argc==3 && !strcmp(argv[1],"space")){
		space(argv[2]);
		exits(nil);
	}
	if(argc!=5 || chdir(argv[2])<0)
		sysfatal("usage: bench phase directory count size");
	n=atoi(argv[3]);
	size=atoi(argv[4]);
	latinit(&lat,Large/Piece > 10000 ? Large/Piece : 10000);
	/* Suurten tiedostojen kuorma on kiinteä 16 MiB; size koskee vain pieniä. */
	if(!strncmp(argv[1],"sparse-",7))
		large(argv[1],0);
	else if(!strncmp(argv[1],"dense-",6))
		large(argv[1],1);
	else if(n<1 || n>10000 || size<1 || size>Maxsize)
		sysfatal("invalid count or size");
	else if(!strcmp(argv[1],"fstat-rtt") || !strcmp(argv[1],"walk-rtt"))
		rtt(argv[1],n);
	else
		small(argv[1],n,size);
	exits(nil);
}
