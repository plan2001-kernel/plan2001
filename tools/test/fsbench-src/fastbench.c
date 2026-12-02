#include <u.h>
#include <libc.h>
#include "fast.h"
#include "lat.h"

/* FAST-moottori suoraan C-kutsuina samalla kuormalla kuin baseline.c:n
 * pienten tiedostojen vaiheet.  Tiedoston avaus ja sulku vastaavat
 * fastref/fastunref-kutsuja, eli samaa kuin 9P-sovittimen walk ja clunk. */
enum { Maxsize=Slot };
static uchar body[Maxsize+1], buf[Maxsize+1];
static Fast *fs;
static u32int dir;

static void
pattern(int k, int start, int size, int version)
{
	int j;

	for(j=0; j<size; j++)
		body[j]=(k*19+(k>>8)+(start+j)*7+version*43)&255;
}

static void
must(int ok, char *op, int k, char *err)
{
	if(!ok)
		sysfatal("%s %08d: %s", op, k, err ? err : "check failed");
}

static void
emit(char *op, int n, uvlong bytes, vlong t, long *cpu, Lat *lat, uvlong *io)
{
	long end[4];
	uvlong p[3];

	t = nsec()-t;
	times(end);
	latreport(lat, p);
	print("BENCH,%s,%d,%llud,%lld,%ld,%ld,%llud,%llud,%llud\n",
		op, n, bytes, t, end[0]-cpu[0], end[1]-cpu[1], p[0], p[1], p[2]);
	print("FASTIO,%s,%llud,%llud,%llud,%llud\n", op,
		fs->reads-io[0], fs->writes-io[1], fs->rbytes-io[2], fs->wbytes-io[3]);
}

static void
phase(char *op, int n, int size, Lat *lat)
{
	char name[32], *err;
	int i, k, *order, tmp;
	u32int oid;
	vlong start;
	long cpu[4];
	uvlong bytes, io[4];

	order = malloc(n*sizeof(int));
	for(i=0; i<n; i++)
		order[i] = i;
	srand(2001);
	for(i=n-1; i>0; i--){
		k = nrand(i+1);
		tmp = order[k]; order[k] = order[i]; order[i] = tmp;
	}
	io[0] = fs->reads; io[1] = fs->writes; io[2] = fs->rbytes; io[3] = fs->wbytes;
	times(cpu);
	start = nsec();
	bytes = 0;
	err = nil;
	for(i=0; i<n; i++){
		k = !strcmp(op, "random-read") ? order[i] : i;
		snprint(name, sizeof name, "%08d", k);
		latbegin(lat);
		if(!strcmp(op, "create")){
			pattern(k, 0, size, 0);
			oid = fastcreate(fs, dir, name, 0660, "glenda", &err);
			must(oid != Nil, op, k, err);
			fastref(fs, oid);
			must(fastwrite(fs, oid, body, size, 0, &err) == size, op, k, err);
			fastunref(fs, oid);
			bytes += size;
		}else if(!strcmp(op, "stat")){
			oid = fastlookup(fs, dir, name);
			must(oid != Nil && fs->obj[oid].length == size, op, k, nil);
		}else{
			oid = fastlookup(fs, dir, name);
			must(oid != Nil, op, k, "missing");
			fastref(fs, oid);
			if(!strcmp(op, "random-read") || !strcmp(op, "sequential-read")){
				pattern(k, 0, size, 0);
				must(fastread(fs, oid, buf, size+1, 0) == size &&
					(fs->backend == Bnull || memcmp(buf, body, size) == 0) &&
					fastread(fs, oid, buf, 1, size) == 0, op, k, nil);
				bytes += size;
			}else if(!strcmp(op, "overwrite")){
				pattern(k, 0, size, 1);
				must(fastwrite(fs, oid, body, size, 0, &err) == size, op, k, err);
				bytes += size;
			}else if(!strcmp(op, "append")){
				pattern(k, size, 1, 1);
				must(fastwrite(fs, oid, body, 1, size, &err) == 1, op, k, err);
				bytes++;
			}else if(!strcmp(op, "verify-updated")){
				pattern(k, 0, size+1, 1);
				must(fastread(fs, oid, buf, size+2, 0) == size+1 &&
					(fs->backend == Bnull || memcmp(buf, body, size+1) == 0), op, k, nil);
				bytes += size+1;
			}else if(!strcmp(op, "remove")){
				must(fastremove(fs, oid, &err) == 0, op, k, err);
			}else
				sysfatal("unknown phase %s", op);
			fastunref(fs, oid);
		}
		latend(lat);
	}
	emit(op, n, bytes, start, cpu, lat, io);
	free(order);
}

static char *phases[] = {
	"create", "stat", "random-read", "sequential-read",
	"overwrite", "append", "verify-updated", "remove",
};

void
main(int argc, char **argv)
{
	int backend, n, size, i, unit;
	char *path, *err;
	vlong t;
	Lat lat;
	u32int slots;

	if(argc != 5 && argc != 6)
		sysfatal("usage: fastbench null|mem|disk volume|- count size [unit]");
	unit = argc == 6 ? atoi(argv[5]) : Slot;
	backend = !strcmp(argv[1], "null") ? Bnull : !strcmp(argv[1], "mem") ? Bmem : Bdisk;
	path = argv[2];
	n = atoi(argv[3]);
	size = atoi(argv[4]);
	if(n < 1 || n > 1000000 || size < 1 || size >= Maxsize)
		sysfatal("invalid count or size");
	slots = n + 16;
	latinit(&lat, n);
	t = nsec();
	fs = fastopen(backend, path, slots, 1, 0, unit);
	print("FASTOPEN,format,%lld,%llud,%llud\n", nsec()-t, fs->writes, fs->wbytes);
	dir = fastcreate(fs, 0, "work", DMDIR|0775, "glenda", &err);
	if(dir == Nil)
		sysfatal("mkdir: %s", err);
	fastref(fs, dir);
	for(i=0; i<nelem(phases); i++){
		if(!strcmp(phases[i], "remove") && backend == Bdisk){
			/* Uudelleenavaus mittaa käynnistyksen tietuetaulun luvun. */
			fastclose(fs);
			t = nsec();
			fs = fastopen(Bdisk, path, 0, 0, 0, unit);
			print("FASTOPEN,mount,%lld,%llud,%llud\n", nsec()-t, fs->reads, fs->rbytes);
			dir = fastlookup(fs, 0, "work");
			fastref(fs, dir);
		}
		phase(phases[i], n, size, &lat);
	}
	/* RAM: kiinteät taulut + nimimerkkijonot (nimi 9 tavua + malloc-otsake). */
	print("FASTRAM,objects=%lud,hash=%lud,stack=%lud,perslot=%d,cyclefreq=%llud\n",
		(ulong)(slots*sizeof(Obj)), (ulong)((fs->hmask+1)*sizeof(u32int)),
		(ulong)(slots*sizeof(u32int)), (int)sizeof(Obj), _tos->cyclefreq);
	fastclose(fs);
	exits(nil);
}
