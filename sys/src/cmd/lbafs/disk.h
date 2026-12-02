/* Experimental disposable-image format, little endian, 4096-byte OID units.
 * Device byte offset = volume offset + OID*4096; OIDs are not sector LBAs.
 * Block 0: magic/version/block count. Block 1: bitmap. Block 2: root.
 * Other blocks: magic, length, mode, mtime, name[128], owner[64], data.
 * Parent is always root. Writes are acknowledged after pwrite, NOT durable.
 * No recovery or atomicity guarantee: never use valuable data or devices.
 */
enum { Block=4096, Head=256, Capacity=Block-Head, Maxblocks=32768 };
typedef struct Disk Disk;
struct Disk { int fd; ulong blocks; uchar bitmap[Block]; };
ulong get32(uchar*);
void put32(uchar*, ulong);
void blockio(Disk*, ulong, uchar*, int);
void diskopen(Disk*, char*, int);
void bitmapwrite(Disk*);
int allocated(Disk*, ulong);
void setallocated(Disk*, ulong, int);
