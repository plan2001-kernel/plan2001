/* Per-operaation latenssi syklilaskurista: nsec() on 9frontissa
 * /dev/bintime-luku eli järjestelmäkutsu, joka vääristäisi lyhyitä operaatioita. */
#include <tos.h>

typedef struct Lat Lat;
struct Lat {
	uvlong	*v;
	int	n, max;
	uvlong	t;
};

static void
latinit(Lat *l, int max)
{
	l->v = malloc(max*sizeof(uvlong));
	if(l->v == nil)
		sysfatal("latency buffer: %r");
	l->n = 0;
	l->max = max;
}

static void
latbegin(Lat *l)
{
	cycles(&l->t);
}

static void
latend(Lat *l)
{
	uvlong t;

	cycles(&t);
	if(l->n < l->max)
		l->v[l->n++] = t - l->t;
}

static int
latcmp(void *a, void *b)
{
	uvlong x, y;

	x = *(uvlong*)a;
	y = *(uvlong*)b;
	return x < y ? -1 : x > y;
}

static uvlong
latns(uvlong c)
{
	if(_tos->cyclefreq == 0)
		return 0;
	return c*1000000000ULL/_tos->cyclefreq;
}

/* p50, p99 ja maksimi nanosekunteina; nollat, jos syklitaajuus puuttuu. */
static void
latreport(Lat *l, uvlong *out)
{
	out[0] = out[1] = out[2] = 0;
	if(l->n == 0)
		return;
	qsort(l->v, l->n, sizeof(uvlong), latcmp);
	out[0] = latns(l->v[l->n/2]);
	out[1] = latns(l->v[(l->n*99)/100 < l->n ? (l->n*99)/100 : l->n-1]);
	out[2] = latns(l->v[l->n-1]);
	l->n = 0;
}
