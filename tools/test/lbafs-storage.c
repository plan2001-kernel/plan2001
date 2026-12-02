#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <thread.h>
#include <9p.h>

/* Native guest probe. The backing disks require distinct fixture labels. */
enum { Block = 4096, Offset = 4096 };
typedef struct Probe Probe;
struct Probe {
	char *name;
	int unit;
	int allowcommit;
	int fd;
};

static Probe probes[] = {
	{"ordered", 2, 1, -1},
	{"failed", 3, 1, -1},
	{"ignored", 4, 0, -1},
	{"torn", 5, 0, -1},
};
static Srv fs;

static int
opendisk(Probe *p)
{
	char path[40], want[40], got[40];
	int fd, n;

	snprint(path, sizeof path, "/dev/sdE%d/data", p->unit);
	fd = open(path, ORDWR);
	if(fd < 0)
		sysfatal("open %s: %r", path);
	n = snprint(want, sizeof want, "LBAFS7A %s\n", p->name);
	if(pread(fd, got, n, 0) != n || memcmp(got, want, n) != 0)
		sysfatal("wrong fixture on %s", path);
	return fd;
}

static int
synccache(Probe *p)
{
	uchar cmd[10] = {0x35};	/* SYNCHRONIZE CACHE(10), whole unit, IMMED clear */
	char path[40], status[32], *end;
	int fd, n, rc;
	long code, data;

	snprint(path, sizeof path, "/dev/sdE%d/raw", p->unit);
	if((fd = open(path, ORDWR)) < 0)
		return -1;
	rc = -1;
	if(write(fd, cmd, sizeof cmd) != sizeof cmd)
		werrstr("raw command: %r");
	else{
		data = write(fd, cmd, 0);	/* Execute the no-data command. */
		/* A zero-byte return from the data phase can precede CHECK CONDITION. */
		n = read(fd, status, sizeof status - 1);
		if(n <= 0)
			werrstr("raw status: %r");
		else{
			status[n] = 0;
			code = strtol(status, &end, 10);
			if(end != status)
				while(*end == ' ')
					end++;
			if(end == status || *end != 0)
				werrstr("invalid raw status");
			else if(data != 0 || code != 0)
				werrstr("SYNCHRONIZE CACHE data=%ld status=%ld", data, code);
			else
				rc = 0;
		}
	}
	close(fd);
	return rc;
}

static void
probewrite(Req *r)
{
	Probe *p = r->fid->file->aux;

	if(p == nil || r->ifcall.offset != 0 || r->ifcall.count != Block){
		respond(r, "expected one probe block");
		return;
	}
	if(pwrite(p->fd, r->ifcall.data, Block, Offset) != Block){
		responderror(r);
		return;
	}
	r->ofcall.count = Block;
	respond(r, nil);
}

static void
probewstat(Req *r)
{
	Dir *d = &r->d;
	Probe *p = r->fid->file->aux;

	if(d->type != (ushort)~0 || d->dev != ~0UL ||
	   d->qid.path != ~0ULL || d->qid.vers != ~0UL || d->qid.type != (uchar)~0 ||
	   d->mode != ~0UL || d->atime != ~0UL || d->mtime != ~0UL || d->length != ~0ULL ||
	   d->name[0] || d->uid[0] || d->gid[0] || d->muid[0]){
		respond(r, "probe requires unchanged fields");
		return;
	}
	if(p == nil || !p->allowcommit){
		respond(r, "stable commit unsupported on this fixture");
		return;
	}
	if(synccache(p) < 0){
		responderror(r);
		return;
	}
	respond(r, nil);
}

static void
serve(void)
{
	File *f;
	char *user = getuser();
	int i;

	fs.tree = alloctree(user, user, DMDIR|0700, nil);
	for(i = 0; i < nelem(probes) - 1; i++){
		probes[i].fd = opendisk(&probes[i]);
		f = createfile(fs.tree->root, probes[i].name, user, 0600, &probes[i]);
		if(f == nil)
			sysfatal("create probe file: %r");
		closefile(f);
	}
	fs.write = probewrite;
	fs.wstat = probewstat;
	postmountsrv(&fs, "lbafsstorage", nil, 0);
}

static void
commit(char *path, char *error)
{
	Dir d, *before, *after;
	char got[ERRMAX];
	int fd, rc;

	fd = open(path, ORDWR);
	if(fd < 0 || (before = dirfstat(fd)) == nil)
		sysfatal("stat before Twstat: %r");
	nulldir(&d);
	d.mode = 0600;
	if(dirfwstat(fd, &d) >= 0)
		sysfatal("nonempty Twstat accepted");
	rerrstr(got, sizeof got);
	if(strstr(got, "probe requires unchanged fields") == nil)
		sysfatal("unexpected nonempty Twstat error: %s", got);

	nulldir(&d);
	rc = dirfwstat(fd, &d);
	rerrstr(got, sizeof got);
	if(strcmp(error, "ok") == 0){
		if(rc < 0)
			sysfatal("unchanged Twstat: %s", got);
		print("TWSTAT ok\n");
	}else{
		if(rc >= 0 || strstr(got, error) == nil)
			sysfatal("expected Twstat error %s, got %d: %s", error, rc, got);
		print("TWSTAT error: %s\n", got);
	}
	after = dirfstat(fd);
	if(after == nil || before->length != after->length || before->mode != after->mode ||
	   before->mtime != after->mtime || before->qid.path != after->qid.path ||
	   before->qid.vers != after->qid.vers || strcmp(before->name, after->name) != 0)
		sysfatal("probe metadata changed across unchanged Twstat");
	free(after);
	free(before);
	close(fd);
}

void
main(int argc, char **argv)
{
	char buf[Block];
	int fd, i;
	long n;

	if(argc == 2 && strcmp(argv[1], "serve") == 0){
		serve();
	}else if(argc == 4 && strcmp(argv[1], "commit") == 0){
		commit(argv[2], argv[3]);
	}else if(argc == 4 && strcmp(argv[1], "write") == 0 && strlen(argv[3]) == 1){
		fd = open(argv[2], OWRITE);
		if(fd < 0)
			sysfatal("open probe file: %r");
		memset(buf, argv[3][0], sizeof buf);
		if(pwrite(fd, buf, sizeof buf, 0) != sizeof buf)
			sysfatal("Twrite: %r");
		print("TWRITE ok\n");
	}else if(argc == 3 && strcmp(argv[1], "raw") == 0){
		for(i = 0; i < nelem(probes) && strcmp(argv[2], probes[i].name) != 0; i++)
			;
		if(i == nelem(probes))
			sysfatal("unknown fixture");
		close(opendisk(&probes[i]));
		if(synccache(&probes[i]) < 0)
			sysfatal("RAW error: %r");
		print("RAW ok\n");
	}else if(argc == 2 && strcmp(argv[1], "read-ok") == 0){
		fd = opendisk(&probes[0]);
		if(pread(fd, buf, sizeof buf, Offset) != sizeof buf)
			sysfatal("read control: %r");
		for(i = 0; i < sizeof buf; i++)
			if(buf[i] != 'C')
				sysfatal("wrong data in read control");
		print("READ control ok\n");
	}else if(argc == 2 && strcmp(argv[1], "read-fault") == 0){
		fd = opendisk(&probes[nelem(probes)-1]);
		n = pread(fd, buf, sizeof buf, Offset + Block);
		print("READ fault=%ld: %r\n", n);
	}else if(argc == 2 && strcmp(argv[1], "tear") == 0){
		fd = opendisk(&probes[nelem(probes)-1]);
		memset(buf, 'N', sizeof buf);
		n = pwrite(fd, buf, sizeof buf, Offset);
		print("TORN write=%ld: %r\n", n);
		/* The host checks the backend error and image at this interruption point. */
	}else
		sysfatal("usage: lbafs-storage serve | write file byte | commit file result | raw fixture | read-ok | read-fault | tear");
	exits(nil);
}
