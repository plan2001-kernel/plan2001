/*
 * etherws - a WebSocket to ethernetd (README.md): GET /ether from the
 * machine's page (-E: its Ethernet card's frames, after the account's
 * session); and to auth/accountd: GET
 * /account from the accounts' page (-C: its passkeys and sessions, with
 * -a accountd's srvname), when -C is given.  One connection, on fd 0 and 1:
 * rc-httpd's request (-r: $request and $reqlines, as webterm -r takes
 * them), else read here (aux/listen1, the tests).  The page's Origin must
 * be the path's; a request without one is not a page's, and is refused.
 *
 * ethernetd (or accountd) is reached through /srv: a pipe of this
 * connection's is posted (/srv/SRVNAME.PID, mode 0660: the host owner's,
 * ORCLOSE), and "conn SRVNAME.PID KIND ADDR" written to /srv/SRVNAME; on the pipe a
 * message is a write, its first byte T (text) or B (binary), as the
 * WebSocket's; X alone from ethernetd ends the connection.  What comes from the page: masked frames with FIN (no
 * fragments), a text at most 8K, a binary message an Ethernet frame (14
 * to 1514 bytes); anything else ends the connection.  ADDR is $remote
 * (the caller's: the browser's address), else $net/remote's, else -.
 *
 *	aux/etherws [-r] [-E machineorigin [-s srvname]]
 *		[-C accountorigin [-a accountsrv]]
 * (-A, the former passkey page's origin, is taken and ignored)
 */
#include <u.h>
#include <libc.h>
#include <mp.h>
#include <libsec.h>
#include "ws.h"

enum {
	Maxtext	= 8192,
	Minframe	= 14,
	Maxframe	= 1514,
};

static char *authorigin, *machineorigin, *accountorigin;
static char *srvname = "ethernetd";
static char *accountsrv = "accountd";
static int fromhttpd;

/* the procs' buffers, not on their stacks */
static uchar downbuf[1+Maxtext], upbuf[1+Maxtext];

/* ethernetd to the browser; its end (or a message of one byte, X: ethernetd's) the WebSocket's */
static void
downstream(int fd)
{
	uchar *buf = downbuf;
	int n;

	while((n = read(fd, buf, sizeof downbuf)) > 1)
		if(wssend(buf[0] == 'T' ? Wstext : Wsbinary, buf+1, n-1) < 0)
			break;
	wssend(Wsclose, nil, 0);
}

/* the browser to ethernetd */
static void
upstream(int fd)
{
	uchar *buf = upbuf;
	long n;
	int op;

	while((op = wsread(buf+1, Maxtext, &n)) >= 0){
		switch(op){
		case 1:		/* text */
			buf[0] = 'T';
			break;
		case 2:		/* binary: a frame */
			if(n < Minframe || n > Maxframe)
				return;
			buf[0] = 'B';
			break;
		case 9:		/* ping */
			wssend(Wspong, buf+1, n);
			continue;
		case 10:	/* pong */
			continue;
		default:	/* close, a continuation, the rest */
			return;
		}
		if(write(fd, buf, 1+n) != 1+n)
			return;
	}
}

/* this connection's pipe to ethernetd (or accountd: srvname) */
static int
dialsrv(char *svc, char *kind)
{
	char name[64], path[80], *addr;
	int p[2], fd, ctl;

	if(pipe(p) < 0)
		return -1;
	snprint(name, sizeof name, "%s.%d", svc, getpid());
	snprint(path, sizeof path, "/srv/%s", name);
	if((fd = create(path, OWRITE|ORCLOSE, 0660)) < 0)
		return -1;
	if(fprint(fd, "%d", p[0]) < 0)
		return -1;
	close(p[0]);
	snprint(path, sizeof path, "/srv/%s", svc);
	if((ctl = open(path, OWRITE)) < 0)
		return -1;
	addr = wsremote();
	if(fprint(ctl, "conn %s %s %s", name, kind, addr) < 0)
		return -1;
	close(ctl);
	/* fd, the posted pipe, stays open: closed at the end, it is removed */
	return p[1];
}

static void
usage(void)
{
	fprint(2, "usage: aux/etherws [-r] [-E machineorigin [-s srvname]] [-C accountorigin [-a accountsrv]]\n");
	exits("usage");
}

void
main(int argc, char **argv)
{
	char *hdr, *path, *up, *o, *kind, *want, *srv;
	int fd, pid, ppid;

	ARGBEGIN{
	case 'r':
		fromhttpd = 1;
		break;
	case 'A':
		authorigin = EARGF(usage());
		break;
	case 'E':
		machineorigin = EARGF(usage());
		break;
	case 's':
		srvname = EARGF(usage());
		break;
	case 'C':
		accountorigin = EARGF(usage());
		break;
	case 'a':
		accountsrv = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	if(argc != 0 || machineorigin == nil && accountorigin == nil)
		usage();

	hdr = fromhttpd ? wshttpdhdr() : wsreadhdr();
	path = wspath(hdr);
	kind = want = nil;
	srv = srvname;
	if(strcmp(path, "/account") == 0 && accountorigin != nil){
		kind = "account";
		want = accountorigin;
		srv = accountsrv;
	}else if(strcmp(path, "/ether") == 0 && machineorigin != nil){
		kind = "ether";
		want = machineorigin;
	}else
		wsreply("404 Not Found");
	up = wsheader(hdr, "Upgrade");
	if(up == nil || cistrcmp(up, "websocket") != 0)
		wsreply("426 Upgrade Required");
	if((o = wsheader(hdr, "Origin")) == nil || strcmp(o, want) != 0)
		wsreply("403 Forbidden");
	if((fd = dialsrv(srv, kind)) < 0)
		wsreply("503 Service Unavailable");
	wsaccept(hdr, nil);
	/* two processes, nothing shared between them but the connection; either's end is both's */
	ppid = getpid();
	switch(pid = rfork(RFPROC|RFFDG)){
	case -1:
		exits("rfork");
	case 0:
		downstream(fd);
		postnote(PNPROC, ppid, "kill");
		exits(nil);
	}
	upstream(fd);
	postnote(PNPROC, pid, "kill");
	exits(nil);
}
