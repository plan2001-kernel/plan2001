#include <u.h>
#include <libc.h>

/*
 * (tools/test/run) semacquire, tsemacquire ja semrelease (#86): ensin
 * yhdessä prosessissa ilman estymistä ja aikarajalla, sitten
 * rfork(RFMEM)-prosessien kesken kuten cwfs:n ja gefs:n jonot
 * (laskuri ohjelman muistissa, cas ensin, semacquire vasta kun se on 0):
 * vuoronvaihto kahden prosessin välillä ja tuottajat ja kuluttajat
 * rajallisessa jonossa.
 */

enum { Rounds = 500, Nprod = 3, Ncons = 3, Nitem = 300, Qsize = 4 };

long ping, pong;

struct {
	long	count;	/* täysiä paikkoja */
	long	avail;	/* vapaita */
	Lock	l;
	int	q[Qsize];
	int	r, w;
	long	sum;
	long	ngot;
} q;

static void
take(long *c)
{
	long v;

	v = *c;
	if(v == 0 || !cas(c, v, v-1))
		if(semacquire(c, 1) != 1)
			sysfatal("semacquire: %r");
}

static void
put(int x)
{
	take(&q.avail);
	lock(&q.l);
	q.q[q.w++ % Qsize] = x;
	unlock(&q.l);
	semrelease(&q.count, 1);
}

static int
get(void)
{
	int x;

	take(&q.count);
	lock(&q.l);
	x = q.q[q.r++ % Qsize];
	unlock(&q.l);
	semrelease(&q.avail, 1);
	return x;
}

static void
child(void (*fn)(int), int arg)
{
	switch(rfork(RFPROC|RFMEM)){
	case -1:
		sysfatal("rfork: %r");
	case 0:
		fn(arg);
		exits(nil);
	}
}

static void
pinger(int)
{
	int i;

	for(i = 0; i < Rounds; i++){
		semacquire(&ping, 1);
		semrelease(&pong, 1);
	}
}

static void
producer(int n)
{
	int i;

	for(i = 0; i < Nitem; i++)
		put(n*Nitem + i + 1);
}

static void
consumer(int)
{
	int x;

	while((x = get()) != 0){
		lock(&q.l);
		q.sum += x;
		q.ngot++;
		unlock(&q.l);
	}
}

void
main(void)
{
	long s, z, odd[2];
	vlong t;
	int i;
	long want;

	s = 0;
	if(semacquire(&s, 0) != 0)
		sysfatal("semacquire on 0 without blocking");
	if(semrelease(&s, 2) != 2 || s != 2)
		sysfatal("semrelease: %ld", s);
	if(semacquire(&s, 1) != 1 || s != 1)
		sysfatal("semacquire: %ld", s);
	if(tsemacquire(&s, 10) != 1 || s != 0)
		sysfatal("tsemacquire: %ld", s);
	z = 0;
	if(tsemacquire(&z, 0) != 0)
		sysfatal("tsemacquire 0 ms");
	t = nsec();
	if(tsemacquire(&z, 100) != 0)
		sysfatal("tsemacquire did not time out");
	if(nsec() - t < 50*1000000LL)
		sysfatal("tsemacquire returned after %lld ns", nsec() - t);
	if(semacquire((long*)((char*)odd + 1), 0) != -1)
		sysfatal("semacquire on an odd address");
	print("one proc: ok\n");

	child(pinger, 0);
	for(i = 0; i < Rounds; i++){
		semrelease(&ping, 1);
		semacquire(&pong, 1);
	}
	waitpid();
	if(ping != 0 || pong != 0)
		sysfatal("ping %ld pong %ld", ping, pong);
	print("ping-pong: %d rounds\n", Rounds);

	q.avail = Qsize;
	for(i = 0; i < Ncons; i++)
		child(consumer, i);
	for(i = 0; i < Nprod; i++)
		child(producer, i);
	for(i = 0; i < Nprod; i++)
		waitpid();
	for(i = 0; i < Ncons; i++)
		put(0);
	for(i = 0; i < Ncons; i++)
		waitpid();
	want = (long)Nprod*Nitem*(Nprod*Nitem+1)/2;
	if(q.ngot != Nprod*Nitem || q.sum != want)
		sysfatal("queue: %ld items, sum %ld, want %d and %ld", q.ngot, q.sum, Nprod*Nitem, want);
	print("queue: %ld items through %d slots\n", q.ngot, Qsize);
	exits(nil);
}
