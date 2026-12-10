/*
 * ws9p - 9P over a WebSocket for a browser client (README.md): GET
 * /9p/fs with Sec-WebSocket-Protocol 9p.plan2001.1, from the page of
 * origin -o.  One connection, on fd 0 and 1, as etherws takes it (-r:
 * rc-httpd's request).  The host owner's: run by the site's front end for
 * each connection.
 *
 *	-> text: session TOKEN	an auth/accountd session (-a: its srvname)
 *	then binary messages both ways, one WebSocket message one 9P
 *	message (its size field the message's length, no fragments)
 *
 * The session is asked of accountd as the host owner asks (admin
 * "session TOKEN": the account's name, active, not expired), at once and
 * every Recheck seconds; one ended (logout, revocation, expiry, a
 * disabled account) ends the connection.  The files are exportfs -r ROOT
 * (-X, /) -P PATTERN (-x, required: the user's whole namespace would
 * include /net, /srv and /proc) as the session's account: auth/asuser
 * with the session's token on its standard input (a genuine dp9ik
 * exchange through the auth server, the user's own namespace, the file
 * server checking the user's permissions).  The token is never an
 * argument and never logged.  -E SERVICE: a /srv file the host owner
 * opens before asuser changes identity and the user's exportfs mounts at
 * /n/events (the raw channel is never exported).  Nothing but the file
 * service: no /net, no /srv of the host owner's.
 *
 * Limits: -m connections an account at once (4: a slot each, a /srv file
 * /srv/ws9p.NAME.N, the host owner's, removed with the connection; one
 * more is refused), each slot held at least a second (so at most -m new
 * exportfs an account a second), Authtime seconds to show the session,
 * -i seconds without a 9P message either way end it (15 minutes), and a
 * peer that answers no ping in Deadtime seconds is gone.  The negotiated
 * msize is at most Maxmsg.
 *
 * The end is a close frame with its status code:
 *	1000	idle (-i)
 *	1001	the peer answered no ping
 *	1002	not the protocol (a text after the session, a bad 9P size)
 *	1011	the file service ended or did not start
 *	4001	no session, or the session ended
 *	4029	the account's connections (-m) in use
 * Before the handshake: 503 (not run as the host owner), 403 (Origin), 404 (path), 400 or 426 (not a
 * WebSocket of this protocol).
 *
 * The log (syslog ws9p, or -l: standard error) has each connection's
 * address, account, end and bytes.
 *
 *	aux/ws9p [-r] -o origin -x pattern [-X root] [-a accountsrv] [-E service]
 *		[-m max] [-i idle] [-l]
 */
#include <u.h>
#include <libc.h>
#include <fcall.h>
#include "ws.h"

/* auth/accountd's connections (../accounts/conn.c) */
int	dialaccountd(char *srv);
void	hangupaccountd(int fd);
char*	askaccountd(int fd, char *req);

enum {
	Maxmsg	= IOHDRSZ+32768,	/* a 9P message: the msize at most */
	Maxtext	= 256,		/* the session's text */
	Authtime	= 30,		/* seconds for the page's session */
	Recheck	= 60,		/* seconds between a session's checks */
	Pingtime	= 30,		/* seconds between pings */
	Deadtime	= 3*Pingtime,	/* seconds without a frame from the peer: gone */
	Minhold	= 1000,		/* ms a slot is held at least */
	Maxslot	= 64,
};

static char proto[] = "9p.plan2001.1";
static char *origin, *pattern, *root = "/", *accountsrv = "accountd", *eventsrv;
static int maxconn = 4, idle = 15*60, lflag, fromhttpd;
static char *addr, *name, tok[128];

/* shared by the procs (RFMEM) */
static Lock endlk;
static int ended;
static int pids[3];
static long lastmsg, lastpeer, started;
static vlong upbytes, downbytes;
static int fsfd = -1;	/* this end of the pipe to exportfs */

static uchar upbuf[Maxmsg], downbuf[Maxmsg];

static void
wlog(char *fmt, ...)
{
	char buf[512];
	va_list arg;

	va_start(arg, fmt);
	vsnprint(buf, sizeof buf, fmt, arg);
	va_end(arg);
	if(lflag)
		fprint(2, "%s ws9p: %s\n", ctime(time(0)), buf);
	else
		syslog(0, "ws9p", "%s", buf);
}

/* askaccountd's alarm, and the session's: a read interrupted, not the proc ended */
static int
alarmnote(void*, char *note)
{
	return strcmp(note, "alarm") == 0;
}

/*
 * accountd's answer to the host owner's "session TOKEN": the session's
 * account name (malloced), nil if it has none (ended, expired, the
 * account disabled) or accountd did not answer
 */
static char*
session(char *t)
{
	char *a, *f[4], *n, *req;
	int fd;

	if((fd = dialaccountd(accountsrv)) < 0){
		wlog("%s: accountd: %r", addr);
		return nil;
	}
	req = smprint("session %s", t);
	a = askaccountd(fd, req);
	hangupaccountd(fd);
	if(req != nil){
		memset(req, 0, strlen(req));	/* the session token */
		free(req);
	}
	if(a == nil){
		wlog("%s: accountd: %r", addr);
		return nil;
	}
	n = nil;
	if(tokenize(a, f, nelem(f)) == 3 && strcmp(f[0], "ok") == 0)
		n = strdup(f[1]);
	free(a);
	return n;
}

/*
 * The end, once, by whichever proc sees it first: the close frame, the
 * other procs killed, the pipe closed (exportfs reads its end and takes
 * its slaves with it); the slot (this process's fd, ORCLOSE) goes when
 * the last proc has gone, held at least Minhold.
 */
static void
finish(int code, char *why)
{
	long held;
	int i;

	lock(&endlk);
	if(ended){
		unlock(&endlk);
		exits(nil);
	}
	ended = 1;
	unlock(&endlk);
	wsclose(code);
	for(i = 0; i < nelem(pids); i++)
		if(pids[i] != 0 && pids[i] != getpid())
			postnote(PNPROC, pids[i], "kill");
	if(fsfd >= 0)
		close(fsfd);
	wlog("%s: %s: %d %s, up %lld down %lld bytes, %lds", addr, name != nil ? name : "-",
		code, why, upbytes, downbytes, time(0)-started);
	memset(tok, 0, sizeof tok);
	held = (time(0)-started)*1000;
	if(held < Minhold)
		sleep(Minhold-held);
	exits(code == 1000 ? nil : why);
}

/* the browser to exportfs: binary messages, each one 9P message */
static void
upstream(void)
{
	uchar *b = upbuf;
	long n;
	int op;

	for(;;){
		op = wsread(b, Maxmsg, &n);
		if(op < 0)
			finish(1000, "closed");
		lastpeer = time(0);
		switch(op){
		case Wsbinary:
			if(n < BIT32SZ+BIT8SZ+BIT16SZ || GBIT32(b) != n)
				finish(1002, "not a 9P message");
			/* Tversion: the msize no more than the frames take */
			if(b[BIT32SZ] == Tversion && n >= BIT32SZ+BIT8SZ+BIT16SZ+BIT32SZ
			&& GBIT32(b+BIT32SZ+BIT8SZ+BIT16SZ) > Maxmsg)
				PBIT32(b+BIT32SZ+BIT8SZ+BIT16SZ, Maxmsg);
			lastmsg = lastpeer;
			upbytes += n;
			if(write(fsfd, b, n) != n)
				finish(1011, "file service ended");
			break;
		case Wsping:
			wssend(Wspong, b, n);
			break;
		case Wspong:
			break;
		case Wsclose:
			finish(1000, "closed by the client");
		default:
			finish(1002, "not a binary message");
		}
	}
}

/* exportfs to the browser */
static void
downstream(void)
{
	int n;

	while((n = read9pmsg(fsfd, downbuf, Maxmsg)) > 0){
		lastmsg = time(0);
		downbytes += n;
		if(wssend(Wsbinary, downbuf, n) < 0)
			finish(1000, "the connection ended");
	}
	finish(1011, "file service ended");
}

/* the session's text: session TOKEN, in Authtime; its account's name */
static char*
hello(void)
{
	char buf[Maxtext+1], *f[3];
	long n;
	int op;

	alarm(Authtime*1000);
	op = wsread((uchar*)buf, Maxtext, &n);
	alarm(0);
	if(op != Wstext)
		finish(4001, "no session");
	buf[n] = 0;
	if(tokenize(buf, f, nelem(f)) != 2 || strcmp(f[0], "session") != 0 || strlen(f[1]) >= sizeof tok){
		memset(buf, 0, sizeof buf);
		finish(4001, "no session");
	}
	strecpy(tok, tok+sizeof tok, f[1]);
	memset(buf, 0, sizeof buf);
	if((name = session(tok)) == nil)
		finish(4001, "no such session");
	return name;
}

/*
 * a slot of the account's: /srv/ws9p.NAME.N, created by this process
 * (ORCLOSE: gone with it, a crash too: /srv is the kernel's); one another
 * user made is not the host owner's, and is removed
 */
static int
slot(void)
{
	char path[128];
	Dir *d;
	int i, fd, try;

	for(i = 0; i < maxconn; i++){
		snprint(path, sizeof path, "/srv/ws9p.%s.%d", name, i);
		for(try = 0; try < 2; try++){
			if((fd = create(path, OWRITE|ORCLOSE|OEXCL, 0600)) >= 0)
				return fd;
			if((d = dirstat(path)) == nil)
				continue;
			if(strcmp(d->uid, getuser()) == 0){
				free(d);
				break;
			}
			wlog("%s: %s: %s is %s's: removed", addr, name, path, d->uid);
			free(d);
			remove(path);
		}
	}
	return -1;
}

/* exportfs as the account: auth/asuser with the token on its standard input; this end of its pipe */
static int
exportfs(void)
{
	char *cmd, *t;
	int p[2], tp[2], ev, i, nul;

	if(pipe(p) < 0 || pipe(tp) < 0)
		return -1;
	ev = -1;
	if(eventsrv != nil && (ev = open(eventsrv, ORDWR)) < 0)
		wlog("%s: event service %s: %r", addr, eventsrv);
	switch(rfork(RFPROC|RFFDG|RFNOTEG|RFNOWAIT|RFREND)){
	case -1:
		return -1;
	case 0:
		/* out of the way first: dup over a low fd must not close one still needed */
		dup(p[1], 30);
		dup(tp[0], 31);
		if(ev >= 0)
			dup(ev, 32);
		nul = open("/dev/null", ORDWR);
		dup(31, 0);
		dup(nul, 1);
		if(!lflag)
			dup(nul, 2);
		dup(30, 3);
		if(ev >= 0)
			dup(32, 4);
		/* nothing else of this process's: the connection, the slot, the pipes' other ends */
		for(i = ev >= 0 ? 5 : 4; i < 100; i++)
			close(i);
		/* exportfs's errors in the log with -l (a pattern it cannot read, …) */
		cmd = smprint("%sexec /bin/exportfs -r %q -P %q <[0=3] >[1=3]%s%s",
			ev >= 0 ? "/bin/mount -n /fd/4 /n/events >[2]/dev/null; " : "",
			root, pattern, lflag ? "" : " >[2]/dev/null", ev >= 0 ? " >[4=]" : "");
		execl("/bin/auth/asuser", "asuser", "-s", accountsrv, "/bin/rc", "-c", cmd, nil);
		_exits("exec");
	}
	close(p[1]);
	close(tp[0]);
	if(ev >= 0)
		close(ev);
	t = smprint("%s\n", tok);
	if(t != nil){
		write(tp[1], t, strlen(t));
		memset(t, 0, strlen(t));
		free(t);
	}
	close(tp[1]);
	return p[0];
}

/* whether this process is the host owner's: accountd answers only its admin connections, and asuser needs it */
static int
ishostowner(void)
{
	char buf[64];
	int fd, n;

	if((fd = open("/dev/hostowner", OREAD)) < 0)
		return 0;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if(n <= 0)
		return 0;
	buf[n] = 0;
	return strcmp(buf, getuser()) == 0;
}

static void
usage(void)
{
	fprint(2, "usage: aux/ws9p [-r] -o origin -x pattern [-X root] [-a accountsrv] [-E service] [-m max] [-i idle] [-l]\n");
	exits("usage");
}

void
main(int argc, char **argv)
{
	char *hdr, *path, *v, *n;
	long now, lastcheck, lastping;
	int slotfd, pid;

	ARGBEGIN{
	case 'r':
		fromhttpd = 1;
		break;
	case 'o':
		origin = EARGF(usage());
		break;
	case 'x':
		pattern = EARGF(usage());
		break;
	case 'X':
		root = EARGF(usage());
		break;
	case 'a':
		accountsrv = EARGF(usage());
		break;
	case 'E':
		eventsrv = EARGF(usage());
		break;
	case 'm':
		maxconn = atoi(EARGF(usage()));
		break;
	case 'i':
		idle = atoi(EARGF(usage()));
		break;
	case 'l':
		lflag = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc != 0 || origin == nil || pattern == nil || maxconn < 1 || maxconn > Maxslot || idle < 1)
		usage();

	quotefmtinstall();	/* %q: exportfs's arguments for rc */
	started = time(0);
	addr = strdup(wsremote());
	if(!ishostowner()){
		wlog("%s: not the host owner (%s)", addr, getuser());
		wsreply("503 Service Unavailable");
	}
	hdr = fromhttpd ? wshttpdhdr() : wsreadhdr();
	path = wspath(hdr);
	if(strcmp(path, "/9p/fs") != 0)
		wsreply("404 Not Found");
	if((v = wsheader(hdr, "Upgrade")) == nil || cistrcmp(v, "websocket") != 0)
		wsreply("426 Upgrade Required");
	if((v = wsheader(hdr, "Origin")) == nil || strcmp(v, origin) != 0)
		wsreply("403 Forbidden");
	if(!wshasproto(hdr, proto))
		wsreply("400 Bad Request");
	wsaccept(hdr, proto);
	atnotify(alarmnote, 1);

	hello();
	if((slotfd = slot()) < 0)
		finish(4029, "the account's connections in use");
	if((fsfd = exportfs()) < 0)
		finish(1011, "file service did not start");
	wlog("%s: %s: connected", addr, name);

	/* three procs sharing memory and fds: either relay's end, or this one's, ends all */
	lastmsg = lastpeer = lastcheck = lastping = time(0);
	pids[0] = getpid();
	switch(pid = rfork(RFPROC|RFMEM)){
	case -1:
		finish(1011, "rfork");
	case 0:
		upstream();
	}
	pids[1] = pid;
	switch(pid = rfork(RFPROC|RFMEM)){
	case -1:
		finish(1011, "rfork");
	case 0:
		downstream();
	}
	pids[2] = pid;
	USED(slotfd);
	for(;;){
		sleep(5*1000);
		now = time(0);
		if(now - lastmsg > idle)
			finish(1000, "idle");
		if(now - lastpeer > Deadtime)
			finish(1001, "no answer to ping");
		if(now - lastping >= Pingtime){
			wssend(Wsping, nil, 0);
			lastping = now;
		}
		if(now - lastcheck >= Recheck){
			lastcheck = now;
			n = session(tok);
			if(n == nil || strcmp(n, name) != 0){
				free(n);
				finish(4001, "the session ended");
			}
			free(n);
		}
	}
}
