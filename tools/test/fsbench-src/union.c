#include <u.h>
#include <libc.h>

static void
directory(char *p)
{
	int fd = create(p, OREAD, DMDIR|0770);
	if(fd < 0) sysfatal("mkdir %s: %r", p);
	close(fd);
}

void
main(int argc, char **argv)
{
	Dir *ds, *d;
	int i, k, fd, members, n;
	char dir[256], path[512], data[128], actual[129];
	vlong start;
	long cpu[4], after[4];

	if(argc != 3) sysfatal("usage: union root members");
	members = atoi(argv[2]);
	if(members<1 || members>20)
		sysfatal("expected 1..20 union members");
	if(rfork(RFNAMEG)<0)
		sysfatal("private union namespace: %r");
	n = 1000;
	for(k=0; k<members; k++){
		snprint(dir,sizeof dir,"%s/m%d-%d",argv[1],members,k);
		directory(dir);
		for(i=k; i<n; i+=members){
			snprint(path,sizeof path,"%s/%020d-u%d-0123456789abcdef.txt",dir,i,k);
			memset(data,i,sizeof data);
			fd = create(path,OWRITE|OEXCL,0640);
			if(fd<0 || write(fd,data,sizeof data)!=sizeof data) sysfatal("write: %r");
			close(fd);
		}
		if(bind(dir,"union",k?MAFTER:MREPL)<0) sysfatal("bind: %r");
	}
	{
		times(cpu);
		start=nsec();
		fd=open("union",OREAD);
		if(fd<0 || dirreadall(fd,&ds)!=n) sysfatal("list: %r");
		free(ds);
		close(fd);
		times(after);
		print("BENCH,union-list,%d,%d,%lld,%ld,%ld\n",n,0,nsec()-start,after[0]-cpu[0],after[1]-cpu[1]);
		times(cpu);
		start=nsec();
		for(i=0;i<n;i++){
			snprint(path,sizeof path,"union/%020d-u%d-0123456789abcdef.txt",i,i%members);
			if((d=dirstat(path))==nil || d->length!=sizeof data) sysfatal("stat: %r");
			free(d);
		}
		times(after);
		print("BENCH,union-stat,%d,%d,%lld,%ld,%ld\n",n,0,nsec()-start,after[0]-cpu[0],after[1]-cpu[1]);
		times(cpu);
		start=nsec();
		for(i=0;i<n;i++){
			snprint(path,sizeof path,"union/%020d-u%d-0123456789abcdef.txt",i,i%members);
			memset(data,i,sizeof data);
			fd=open(path,OREAD);
			if(fd<0 || readn(fd,actual,sizeof actual)!=sizeof data || memcmp(data,actual,sizeof data)) sysfatal("read: %r");
			close(fd);
		}
		times(after);
		print("BENCH,union-read,%d,%d,%lld,%ld,%ld\n",n,n*(int)sizeof data,nsec()-start,after[0]-cpu[0],after[1]-cpu[1]);
	}
	exits(nil);
}
