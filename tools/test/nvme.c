#include <u.h>
#include <libc.h>

enum { Block = 4096, Offset = 4096 };

void
main(int argc, char **argv)
{
	uchar cdb[10];
	char path[64], block[Block], status[32];
	int fd, raw;
	long n;

	if(argc != 2)
		sysfatal("usage: nvme /dev/sdXX");
	snprint(path, sizeof path, "%s/data", argv[1]);
	if((fd = open(path, OWRITE)) < 0)
		sysfatal("open %s: %r", path);
	memset(block, 'N', Block);
	if(pwrite(fd, block, Block, Offset) != Block)
		sysfatal("pwrite: %r");
	close(fd);

	/* SYNCHRONIZE CACHE (10) over the whole unit, no data phase */
	snprint(path, sizeof path, "%s/raw", argv[1]);
	if((raw = open(path, ORDWR)) < 0)
		sysfatal("open %s: %r", path);
	memset(cdb, 0, sizeof cdb);
	cdb[0] = 0x35;
	if(write(raw, cdb, sizeof cdb) != sizeof cdb)
		sysfatal("command: %r");
	read(raw, block, 0);	/* data phase; the status says how it went */
	if((n = read(raw, status, sizeof status - 1)) <= 0)
		sysfatal("status: %r");
	status[n] = 0;
	print("NVMe flush status=%ld\n", strtol(status, nil, 0));
	close(raw);
	exits(nil);
}
