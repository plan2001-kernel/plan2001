/*
 * FAST-tutkimusprototyyppi: kiinteän kapasiteetin tiedostot ennalta
 * muodostetuissa 4 KiB:n sloteissa.  Ei tuotantokäyttöön: ei journalia,
 * ei kaatumisen jälkeistä palautusta eikä pysyvyyslupausta.
 *
 * Levyasettelu (little endian):
 *	lohko 0: superlohko (magic, slotit, tietueen ja slotin koko, alueiden alut)
 *	tietuetaulu: nslots × 256 tavua (kaksi per 512 tavun sektori)
 *	data-alue: nslots × 4096 tavua
 * OID = tietueen indeksi = slotin indeksi.  Slotin osoite lasketaan:
 *	database + OID*Slot.  Osoitetaulukkoa, indeksilohkoja tai bittikarttaa
 * ei ole levyllä; vapaat slotit ja nimiavaruus johdetaan tietueista RAMiin.
 * Hakemisto on tietue ilman käytettyä dataa; hakemistosivuja ei ole.
 * Qid.path = generation<<32 | OID; generation on tietueessa ja kasvaa,
 * kun tietue vapautetaan, joten globaalia laskuria ei kirjoiteta.
 */
enum {
	Sect=512, Slot=4096, Rec=256, Namemax=128, Uidmax=28,
	Fused=1, Forphan=2,
	Bnull=0, Bmem, Bdisk,
	Nil=~0U,
};

typedef struct Obj Obj;
typedef struct Fast Fast;

struct Obj {
	u32int	gen, parent, mode, mtime, vers, length, flags;
	char	*name;
	char	uid[Uidmax];
	u32int	first, next, prev;	/* hakemiston lapset, Nil = ei ole */
	u32int	hnext;		/* nimihajautuksen ketju */
	int	refs;		/* avoimet fidit tai muut viittaukset */
	uchar	dirty;		/* tietue muuttunut RAMissa */
	uchar	unlinked;	/* poistettu nimiavaruudesta, vapautus viimeisellä unrefillä */
};

struct Fast {
	int	backend;
	int	fd;
	int	sync;		/* 1: tietue kirjoitetaan jokaisessa muutoksessa */
	int	unit;		/* I/O-yksikkö: 512 (sektori) tai 4096 (sivu) */
	uchar	*mem;
	u32int	nslots;
	vlong	tablebase, database;
	Obj	*obj;
	u32int	*hash, hmask;
	u32int	*free, nfree;
	uvlong	reads, writes, rbytes, wbytes;
};

Fast*	fastopen(int backend, char *path, u32int nslots, int format, int sync, int unit);
void	fastclose(Fast*);
u32int	fastlookup(Fast*, u32int dir, char *name);
u32int	fastcreate(Fast*, u32int dir, char *name, u32int mode, char *uid, char **err);
long	fastread(Fast*, u32int oid, void *buf, long n, vlong off);
long	fastwrite(Fast*, u32int oid, void *buf, long n, vlong off, char **err);
int	fasttrunc(Fast*, u32int oid, vlong len, char **err);
int	fastrename(Fast*, u32int oid, char *name, char **err);
int	fastremove(Fast*, u32int oid, char **err);
void	fastref(Fast*, u32int oid);
void	fastunref(Fast*, u32int oid);
void	fastflush(Fast*, u32int oid);
