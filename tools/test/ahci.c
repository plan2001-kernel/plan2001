#include <u.h>
#include <libc.h>

enum { Block = 4096, Offset = 4096 };

void
main(int argc, char **argv)
{
	char label[40], expected[40], block[Block], *name;
	int fd, i, len;
	long n;

	if(argc != 3)
		sysfatal("usage: ahci device control|read|rmw|split");
	name = argv[2];
	fd = open(argv[1], ORDWR);
	if(fd < 0)
		sysfatal("open %s: %r", argv[1]);
	len = snprint(expected, sizeof expected, "AHCI test %s\n", name);
	if(pread(fd, label, len, 0) != len || memcmp(label, expected, len) != 0)
		sysfatal("wrong fixture on %s", argv[1]);

	if(strcmp(name, "control") == 0){
		memset(block, 'N', Block);
		if(pwrite(fd, block, Block, Offset) != Block)
			sysfatal("aligned pwrite: %r");
		if(pwrite(fd, "X", 1, Offset + 17) != 1)
			sysfatal("unaligned pwrite: %r");
		if(pread(fd, block, Block, Offset) != Block)
			sysfatal("aligned pread: %r");
		for(i = 0; i < Block; i++)
			if(block[i] != (i == 17 ? 'X' : 'N'))
				sysfatal("control data differs at %d", i);
		print("AHCI control ok\n");
	}else{
		memset(block, 'N', Block);
		if(strcmp(name, "read") == 0)
			n = pread(fd, block, Block, Offset);
		else if(strcmp(name, "rmw") == 0)
			n = pwrite(fd, block, 1, Offset + 17);
		else if(strcmp(name, "split") == 0)
			n = pwrite(fd, block, Block, Offset);
		else
			sysfatal("unknown fixture %s", name);
		if(n < 0)
			print("AHCI %s result=%ld: %r\n", name, n);
		else
			print("AHCI %s result=%ld\n", name, n);
	}
	close(fd);
	exits(nil);
}
