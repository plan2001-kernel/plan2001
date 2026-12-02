#include <u.h>
#include <libc.h>
#include "lat.h"

/* Mittauskerrosten alimmat osat: ajanotto, järjestelmäkutsu, putken
 * edestakainen viesti, raaka devsd-I/O ja palvelinprosessin CPU/RAM. */
static void
line(char *op, int n, vlong t, Lat *l)
{
	uvlong p[3];

	latreport(l, p);
	print("MICRO,%s,%d,%lld,%llud,%llud,%llud\n", op, n, t, p[0], p[1], p[2]);
}

static void
timing(int n)
{
	Lat l;
	vlong t;
	int i;

	latinit(&l, n);
	t = nsec();
	for(i=0; i<n; i++){
		latbegin(&l);
		nsec();
		latend(&l);
	}
	line("nsec", n, nsec()-t, &l);
}

static void
syscall(int n)
{
	Lat l;
	vlong t;
	int i, fd;

	if((fd = open("/dev/null", OREAD)) < 0)
		sysfatal("open /dev/null: %r");
	latinit(&l, n);
	t = nsec();
	for(i=0; i<n; i++){
		latbegin(&l);
		seek(fd, 0, 0);
		latend(&l);
	}
	line("seek-syscall", n, nsec()-t, &l);
	t = nsec();
	for(i=0; i<n; i++){
		latbegin(&l);
		pread(fd, &i, 0, 0);
		latend(&l);
	}
	line("devnull-read", n, nsec()-t, &l);
}

/* Kaksi prosessia ja kaksi putkea: sama siirtymä kuin 9P:n pyyntö ja vastaus
 * ilman mount-ajuria ja palvelimen 9P-käsittelyä. */
static void
pipes(int n, int size)
{
	int a[2], b[2], i;
	char msg[8192];
	Lat l;
	vlong t;

	if(pipe(a) < 0 || pipe(b) < 0)
		sysfatal("pipe: %r");
	switch(rfork(RFPROC|RFFDG)){
	case -1:
		sysfatal("fork: %r");
	case 0:
		for(i=0; i<n; i++)
			if(read(a[1], msg, size) != size || write(b[1], msg, size) != size)
				sysfatal("echo: %r");
		exits(nil);
	}
	latinit(&l, n);
	memset(msg, 'x', size);
	t = nsec();
	for(i=0; i<n; i++){
		latbegin(&l);
		if(write(a[0], msg, size) != size || read(b[0], msg, size) != size)
			sysfatal("ping: %r");
		latend(&l);
	}
	t = nsec()-t;
	waitpid();
	snprint(msg, sizeof msg, "pipe-rtt-%d", size);
	line(msg, n, t, &l);
}

/* Raaka devsd: kertaluonteinen, levyn alku on kertakäyttöisen testilevyn. */
static void
device(char *path, int n)
{
	static int sizes[] = { 512, 4096, 8192, 32768, 131072 };
	uchar *b;
	int fd, i, s, w;
	vlong t, off;
	Lat l;
	char name[64];
	Dir *d;

	if((fd = open(path, ORDWR)) < 0 || (d = dirfstat(fd)) == nil)
		sysfatal("open %s: %r", path);
	b = mallocz(131072, 1);
	latinit(&l, n);
	for(w=0; w<2; w++)
	for(s=0; s<nelem(sizes); s++){
		t = nsec();
		for(i=0; i<n; i++){
			off = (vlong)i*sizes[s] % (256LL<<20);
			latbegin(&l);
			if((w ? pwrite(fd, b, sizes[s], off) : pread(fd, b, sizes[s], off)) != sizes[s])
				sysfatal("%s: %r", path);
			latend(&l);
		}
		snprint(name, sizeof name, "dev-%s-seq-%d", w ? "write" : "read", sizes[s]);
		line(name, n, nsec()-t, &l);
	}
	srand(2001);
	t = nsec();
	for(i=0; i<n; i++){
		off = (vlong)nrand(d->length/4096) * 4096;
		latbegin(&l);
		if(pread(fd, b, 4096, off) != 4096)
			sysfatal("%s: %r", path);
		latend(&l);
	}
	line("dev-read-random-4096", n, nsec()-t, &l);
	close(fd);
}

/* Prosessien CPU (ms) ja muisti (KiB) /proc/n/status-tiedostosta. */
static void
proc(char *name)
{
	Dir *d;
	int fd, n, i, j;
	char path[64], buf[512], *f[32];
	long user, sys, mem;

	user = sys = mem = 0;
	if((fd = open("/proc", OREAD)) < 0)
		sysfatal("/proc: %r");
	n = dirreadall(fd, &d);
	close(fd);
	for(i=0; i<n; i++){
		snprint(path, sizeof path, "/proc/%s/status", d[i].name);
		if((fd = open(path, OREAD)) < 0)
			continue;
		j = read(fd, buf, sizeof buf-1);
		close(fd);
		if(j <= 0)
			continue;
		buf[j] = 0;
		if(tokenize(buf, f, nelem(f)) < 10 || strcmp(f[0], name))
			continue;
		user += atol(f[3]);
		sys += atol(f[4]);
		mem += atol(f[9]);
	}
	print("PROC,%s,%ld,%ld,%ld\n", name, user, sys, mem);
}

/* Ajoittaa yhden komennon kokonaisuutena, esim. palvelimen sync-pyynnön. */
static void
timed(char *op, char **argv)
{
	vlong t;
	Waitmsg *w;

	t = nsec();
	switch(fork()){
	case -1:
		sysfatal("fork: %r");
	case 0:
		if(strchr(argv[0], '/') == nil)
			exec(smprint("/bin/%s", argv[0]), argv);
		exec(argv[0], argv);
		sysfatal("exec %s: %r", argv[0]);
	}
	if((w = wait()) == nil)
		sysfatal("wait: %r");
	t = nsec()-t;
	if(w->msg[0])
		sysfatal("%s: %s", op, w->msg);
	print("BENCH,%s,1,0,%lld,0,0,%lld,%lld,%lld\n", op, t, t, t, t);
}

void
main(int argc, char **argv)
{
	if(argc >= 4 && !strcmp(argv[1], "time")){
		timed(argv[2], argv+3);
		exits(nil);
	}
	if(argc == 3 && !strcmp(argv[1], "proc")){
		proc(argv[2]);
		exits(nil);
	}
	if(argc == 3 && !strcmp(argv[1], "device")){
		device(argv[2], 2000);
		exits(nil);
	}
	if(argc != 1)
		sysfatal("usage: micro [proc name | device path | time op command...]");
	timing(100000);
	syscall(100000);
	pipes(20000, 64);
	pipes(20000, 4096);
	exits(nil);
}
