/* laiteavaimet (devkey.c) */
enum {
	Dkpub	= 65,	/* P-256-piste pakkaamattomana: 04 x y */
};

int	dkpub(char *spki, uchar pub[Dkpub]);
char*	dkverify(uchar pub[Dkpub], char *msg, char *sig);
