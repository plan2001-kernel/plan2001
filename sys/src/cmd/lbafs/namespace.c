#include <u.h>
#include <libc.h>
#include "disk.h"

static void
must(int ok, char *what)
{
	if(!ok)
		sysfatal("namespace test: %s: %r", what);
}

static void
put(char *path, char *s, ulong mode)
{
	int fd;

	fd=create(path, OWRITE, mode);
	must(fd>=0, path);
	must(write(fd, s, strlen(s))==strlen(s), "write fixture");
	close(fd);
}

static void
checkfd(int fd, char *s)
{
	char b[64];
	int n;

	n=pread(fd, b, sizeof b, 0);
	must(n==strlen(s) && memcmp(b,s,n)==0, "file contents");
}

static void
check(char *path, char *s)
{
	int fd;

	fd=open(path, OREAD);
	must(fd>=0, path);
	checkfd(fd,s);
	close(fd);
}

static Qid
identity(int fd, ulong mode)
{
	Dir *d;
	Qid q;

	d=dirfstat(fd);
	must(d!=nil && d->mode==mode, "file stat and mode");
	q=d->qid;
	free(d);
	return q;
}

static void
attach(char *srv)
{
	int fd;

	fd=open(srv, ORDWR);
	must(fd>=0, "open service");
	must(mount(fd, -1, "mnt", MREPL|MCREATE, "")>=0, "mount service");
	close(fd);
}

static void
unionview(int first)
{
	must(bind("mnt/left", "union", MREPL|(first ? MCREATE : 0))>=0,
		"bind left directory");
	must(bind("mnt/right", "union", first ? MBEFORE : MAFTER|MCREATE)>=0,
		"bind right directory");
	check("union/shared", first ? "right" : "left");
}

static void
denied(int result, char *what)
{
	char err[ERRMAX];

	rerrstr(err, sizeof err);
	must(result<0 && strstr(err, "permission denied")!=nil, what);
}

static void
permissions(void)
{
	Dir d;

	denied(open("mnt/left/replaced", OWRITE), "deny write open");
	denied(open("mnt/left/replaced", OREAD|OTRUNC), "deny truncating open");
	denied(open("mnt/sealed/hidden", OREAD), "deny read open");
	denied(create("mnt/sealed/new", OWRITE, 0600), "deny create");
	denied(remove("mnt/sealed/hidden"), "deny remove");
	nulldir(&d);
	d.name="renamed";
	denied(dirwstat("mnt/sealed/hidden", &d), "deny rename");
	must(access("mnt/sealed/hidden", AEXIST)>=0 &&
		access("mnt/sealed/renamed", AEXIST)<0 &&
		access("mnt/sealed/new", AEXIST)<0, "denied operations changed directory");
	check("mnt/left/replaced", "replacement");
}

static int
inuse(uvlong path)
{
	uchar b;
	int fd;
	ulong oid;

	/* The disposable test volume has one bitmap block. */
	oid=path&0xFFFFFFFFULL;
	must(oid>2 && oid<Block*8, "object block range");
	fd=open("disk", OREAD);
	must(fd>=0, "open image bitmap");
	must(pread(fd, &b, 1, Block+oid/8)==1, "read object bitmap bit");
	close(fd);
	return (b>>(oid%8))&1;
}

static void
signalpeer(int fd)
{
	must(write(fd,"x",1)==1, "signal peer");
}

static void
waitpeer(int fd)
{
	char c;

	must(read(fd,&c,1)==1 && c=='x', "wait for peer");
}

static void
fixtures(char *srv)
{
	int fd;
	Dir d;

	attach(srv);
	fd=create("mnt/left", OREAD, DMDIR|0700);
	must(fd>=0, "create left directory");
	close(fd);
	fd=create("mnt/right", OREAD, DMDIR|0700);
	must(fd>=0, "create right directory");
	close(fd);
	fd=create("mnt/sealed", OREAD, DMDIR|0700);
	must(fd>=0, "create permission fixture directory");
	close(fd);
	put("mnt/left/shared", "left", 0600);
	put("mnt/right/shared", "right", 0600);
	put("mnt/left/replaced", "original", 0600);
	put("mnt/sealed/hidden", "hidden", 0200);
	nulldir(&d);
	d.mode=DMDIR|0500;
	must(dirwstat("mnt/sealed", &d)>=0, "seal fixture directory");
	must(unmount(nil,"mnt")>=0, "unmount fixtures");
}

static uvlong
replacement(void)
{
	int fd;
	Qid q;

	fd=open("mnt/left/replaced", OREAD);
	must(fd>=0, "open replacement");
	checkfd(fd,"replacement");
	q=identity(fd,0400);
	close(fd);
	return q.path;
}

static void
persist(int restart)
{
	int fd;
	uvlong path, saved;

	path=replacement();
	if(restart){
		fd=open("qid", OREAD);
		must(fd>=0 && read(fd,&saved,sizeof saved)==sizeof saved, "load expected Qid");
		must(path==saved, "Qid path changed across restart");
	}else{
		fd=create("qid", OWRITE, 0600);
		must(fd>=0 && write(fd,&path,sizeof path)==sizeof path, "save expected Qid");
	}
	close(fd);
}

static void
clientb(int peer, char *srv, int restart)
{
	waitpeer(peer);
	must(access("mnt/left", AEXIST)<0 && access("union/shared", AEXIST)<0,
		"client A mounts leaked into client B");
	attach(srv);
	unionview(1);
	if(!restart){
		put("union/from-b", "B", 0600);
		must(remove("mnt/left/replaced")>=0, "unlink while client A holds fid");
		put("mnt/left/replaced", "replacement", 0400);
	}else
		persist(1);
	check("mnt/right/from-a","A");
	check("mnt/left/from-b","B");
	must(access("mnt/left/from-a", AEXIST)<0 &&
		access("mnt/right/from-b", AEXIST)<0, "union created in wrong directory");
	permissions();
	must(unmount(nil,"union")>=0 && unmount(nil,"mnt")>=0, "unmount client B");
	signalpeer(peer);
}

void
main(int argc, char **argv)
{
	int p[2], pid, fd, i, restart;
	uvlong old;
	Waitmsg *w;

	if(argc!=3 || (strcmp(argv[1],"exercise") && strcmp(argv[1],"restart")))
		sysfatal("usage: namespace-test exercise|restart /srv/service");
	restart=strcmp(argv[1],"restart")==0;
	if(!restart)
		fixtures(argv[2]);
	must(pipe(p)>=0, "create synchronization pipe");
	pid=rfork(RFPROC|RFNAMEG|RFFDG);
	must(pid>=0, "fork independent namespace");
	if(pid==0){
		close(p[0]);
		clientb(p[1],argv[2],restart);
		exits(nil);
	}

	close(p[1]);
	attach(argv[2]);
	unionview(0);
	fd=-1;
	old=0;
	if(!restart){
		put("union/from-a","A",0600);
		fd=open("mnt/left/replaced", OREAD);
		must(fd>=0, "open original fid");
		old=identity(fd,0600).path;
	}
	signalpeer(p[0]);
	waitpeer(p[0]);
	close(p[0]);
	w=wait();
	must(w!=nil && w->pid==pid && !w->msg[0], "client B exit");
	free(w);

	check("union/shared","left");
	check("union/from-a","A");
	check("union/from-b","B");
	if(!restart){
		checkfd(fd,"original");
		must(identity(fd,0600).path==old && replacement()!=old, "fid identity after recreation");
		must(inuse(old), "original block reclaimed with open fid");
		close(fd);
		for(i=0;i<100 && inuse(old);i++)
			sleep(10);
		must(!inuse(old), "original block not reclaimed after last close");
	}
	persist(restart);
	permissions();
	must(unmount(nil,"union")>=0 && unmount(nil,"mnt")>=0, "unmount client A");
	exits(nil);
}
