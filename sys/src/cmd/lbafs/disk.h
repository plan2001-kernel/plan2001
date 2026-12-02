/* Disposable-image format v3, little endian, 4096-byte OID units.
 * Device byte offset = volume offset + OID*4096; OIDs are not sector LBAs.
 * 0: superblock (magic, version, block count, next identity); then
 * ceil(block count/32768) bitmap blocks; then the root object.
 * Objects: magic[8], length, mode, mtime, unlinked,
 * reserved[128], owner[64], parent OID, directory overflow OID, generation.
 * Directory payload: 29 fixed records (OID, name[128]); OID 0 is vacant.
 * Overflow pages have LBADENT2 magic, next at 220 and the same records.
 * Sequential records grow until volume ENOSPC, with no fixed entry cap.
 * Regular files use bytes 256..4095 inline until external flag at 28 is set.
 * At 24 is a root index block: 1024 pointers to leaf blocks, each with
 * 1024 data-block pointers. Zero pointers are sparse holes. Generation plus OID
 * forms Qid.path; generation never wraps. Removed objects remain allocated
 * until their last File reference closes. Clean reopen reclaims tombstones.
 * RAM lib9p tree caches directory lookup/enumeration; no B-tree.
 * Writes acknowledge pwrite, NOT durable commit. No crash recovery/atomicity.
 */
enum { Block=4096, Head=256, Capacity=Block-Head, Maxblocks=1048576,
       Record=132, Slots=Capacity/Record };
typedef struct Disk Disk;
struct Disk {
	int fd;
	ulong blocks, generation, maps, root, hint, free;
	uvlong reads, writes, allocations, payloadreads, payloadwrites;
	uchar *bitmap;
};
ulong get32(uchar*);
void put32(uchar*, ulong);
void blockio(Disk*, ulong, uchar*, int);
void diskopen(Disk*, char*, int, int);
void bitmapwrite(Disk*);
void freeblock(Disk*, ulong);
int allocated(Disk*, ulong);
void setallocated(Disk*, ulong, int);
ulong allocblock(Disk*);
ulong newgeneration(Disk*);
int dirinsert(Disk*, ulong, ulong, char*);
void dirchange(Disk*, ulong, ulong, char*);
void dirfree(Disk*, ulong);
void dataread(Disk*, uchar*, uvlong, uchar*, ulong);
int datawrite(Disk*, uchar*, uvlong, uchar*, ulong, ulong);
int dataresize(Disk*, uchar*, ulong, ulong);
void datavalidate(Disk*, uchar*, uchar*);
void datafree(Disk*, uchar*);
