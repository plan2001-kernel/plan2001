/* Disposable-image format v2, little endian, 4096-byte OID units.
 * Device byte offset = volume offset + OID*4096; OIDs are not sector LBAs.
 * 0: superblock (magic, version, block count, next identity); 1: bitmap;
 * 2: root object. Objects: magic[8], length, mode, mtime, unlinked,
 * reserved[128], owner[64], parent OID, directory overflow OID, generation.
 * Directory payload: 29 fixed records (OID, name[128]); OID 0 is vacant.
 * Overflow pages have LBADENT2 magic, next at 220 and the same records.
 * Sequential records grow until volume ENOSPC, with no fixed entry cap.
 * Regular files remain inline, 3840 bytes maximum. Generation plus OID
 * forms Qid.path; generation never wraps. Removed objects remain allocated
 * until their last File reference closes. Clean reopen reclaims tombstones.
 * RAM lib9p tree caches directory lookup/enumeration; no B-tree.
 * Writes acknowledge pwrite, NOT durable commit. No crash recovery/atomicity.
 */
enum { Block=4096, Head=256, Capacity=Block-Head, Maxblocks=32768,
       Record=132, Slots=Capacity/Record };
typedef struct Disk Disk;
struct Disk {
	int fd;
	ulong blocks, generation;
	uvlong reads, writes;
	uchar bitmap[Block];
};
ulong get32(uchar*);
void put32(uchar*, ulong);
void blockio(Disk*, ulong, uchar*, int);
void diskopen(Disk*, char*, int);
void bitmapwrite(Disk*);
int allocated(Disk*, ulong);
void setallocated(Disk*, ulong, int);
ulong allocblock(Disk*);
ulong newgeneration(Disk*);
int dirinsert(Disk*, ulong, ulong, char*);
void dirchange(Disk*, ulong, ulong, char*);
void dirfree(Disk*, ulong);
