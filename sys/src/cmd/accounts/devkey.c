/*
 * Laiteavaimet (#107): selaimen WebCryptolla tekemä ECDSA P-256
 * -avainpari, jonka yksityinen puoli ei lähde laitteesta (non-extractable).
 * Sivu allekirjoittaa yhden rivin
 *
 *	plan2001-device-v1 PURPOSE ORIGIN CHALLENGE
 *
 * ja lähettää julkisen avaimen SPKI:nä (exportKey('spki'), base64url)
 * ja allekirjoituksen WebCrypton raakamuodossa r||s (64 tavua, base64url).
 * Tarkoitus, alkuperä ja kertakäyttöinen haaste sitovat allekirjoituksen
 * yhteen pyyntöön; accountd tarkistaa alkuperän ja haasteen.
 */
#include <u.h>
#include <libc.h>
#include <mp.h>
#include <libsec.h>
#include <webauthn.h>
#include "devkey.h"

/* SPKI:n (B64) P-256-piste pub:iin; -1, jos se ei ole sellainen */
int
dkpub(char *spki, uchar pub[Dkpub])
{
	if(!wab64uok(spki, 120, 124))
		return -1;
	return waspkipub(spki, pub);
}

/* rivin msg allekirjoitus sig (B64, r||s) avaimella pub; nil, jos se pätee */
char*
dkverify(uchar pub[Dkpub], char *msg, char *sig)
{
	uchar b[64], d[SHA2_256dlen];
	ECdomain dom;
	ECpub *p;
	mpint *r, *s;
	int ok;

	if(!wab64uok(sig, 86, 86) || wab64udec(sig, b, sizeof b) != sizeof b)
		return "bad signature";
	sha2_256((uchar*)msg, strlen(msg), d, nil);
	ecdominit(&dom, secp256r1);
	if((p = ecdecodepub(&dom, pub, Dkpub)) == nil){
		ecdomfree(&dom);
		return "bad public key";
	}
	r = betomp(b, 32, nil);
	s = betomp(b+32, 32, nil);
	ok = ecdsaverify(&dom, p, d, sizeof d, r, s);
	mpfree(r);
	mpfree(s);
	ecpubfree(p);
	ecdomfree(&dom);
	return ok ? nil : "bad signature";
}
