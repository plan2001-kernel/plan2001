#include <u.h>
#include <libc.h>
#include <mp.h>
#include <libsec.h>
#include "ws.h"

static char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

void
wsreply(char *status)
{
	fprint(1, "HTTP/1.1 %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", status);
	exits(status);
}

/* the request up to its blank line, as a string */
char*
wsreadhdr(void)
{
	static char buf[Wsmaxhdr+1];
	int n;

	for(n = 0; n < Wsmaxhdr; n++){
		if(read(0, buf+n, 1) != 1)
			exits("eof");
		buf[n+1] = 0;
		if(n >= 3 && strcmp(buf+n-3, "\r\n\r\n") == 0)
			return buf;
	}
	wsreply("431 Request Header Fields Too Large");
	return nil;
}

/* the request rc-httpd has read (-r): its request line and header lines, one to a line */
char*
wshttpdhdr(void)
{
	char *req, *lines, *p, *e, *buf;
	int n;

	req = getenv("request");
	lines = getenv("reqlines");
	if(req == nil || lines == nil)
		wsreply("400 Bad Request");
	buf = malloc(strlen(req) + 2*strlen(lines) + 8);
	if(buf == nil)
		wsreply("500 Internal Server Error");
	n = sprint(buf, "%s\r\n", req);
	for(p = lines; *p != 0; p = e+1){
		if((e = strchr(p, '\n')) == nil)
			e = p + strlen(p);
		if(e > p){
			memmove(buf+n, p, e-p);
			n += e-p;
			strcpy(buf+n, "\r\n");
			n += 2;
		}
		if(*e == 0)
			break;
	}
	strcpy(buf+n, "\r\n");
	if(n + 2 > Wsmaxhdr)
		wsreply("431 Request Header Fields Too Large");
	return buf;
}

/* the value of header name, or nil */
char*
wsheader(char *hdr, char *name)
{
	static char val[Wsmaxhdr];
	char *p, *e;
	int n;

	n = strlen(name);
	for(p = hdr; (p = strstr(p, "\r\n")) != nil; ){
		p += 2;
		if(cistrncmp(p, name, n) == 0 && p[n] == ':'){
			p += n+1;
			while(*p == ' ' || *p == '\t')
				p++;
			if((e = strstr(p, "\r\n")) == nil || e-p >= sizeof val)
				return nil;
			memmove(val, p, e-p);
			val[e-p] = 0;
			return val;
		}
	}
	return nil;
}

/* a GET's path (malloced, without its query); else 405 or 400 */
char*
wspath(char *hdr)
{
	char *path, *e;

	if(strncmp(hdr, "GET /", 5) != 0)
		wsreply("405 Method Not Allowed");
	path = hdr+4;
	if((e = strpbrk(path, " ?")) == nil)
		wsreply("400 Bad Request");
	return smprint("%.*s", (int)(e-path), path);
}

/* whether Sec-WebSocket-Protocol's comma-separated list names proto */
int
wshasproto(char *hdr, char *proto)
{
	char *v, *p, *e;
	int n;

	if((v = wsheader(hdr, "Sec-WebSocket-Protocol")) == nil)
		return 0;
	n = strlen(proto);
	for(p = v; *p != 0; p = e){
		while(*p == ' ' || *p == '\t' || *p == ',')
			p++;
		e = p + strcspn(p, " \t,");
		if(e-p == n && strncmp(p, proto, n) == 0)
			return 1;
	}
	return 0;
}

/* the handshake's answer; proto, if not nil, the subprotocol chosen */
void
wsaccept(char *hdr, char *proto)
{
	char *key, *v, buf[128], accept[64];
	uchar digest[SHA1dlen];

	if((v = wsheader(hdr, "Sec-WebSocket-Version")) == nil || strcmp(v, "13") != 0)
		wsreply("426 Upgrade Required");
	if((key = wsheader(hdr, "Sec-WebSocket-Key")) == nil || strlen(key) > 64)
		wsreply("400 Bad Request");
	snprint(buf, sizeof buf, "%s%s", key, guid);
	sha1((uchar*)buf, strlen(buf), digest, nil);
	enc64(accept, sizeof accept, digest, SHA1dlen);
	fprint(1, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
		"Connection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n%s%s%s\r\n", accept,
		proto != nil ? "Sec-WebSocket-Protocol: " : "", proto != nil ? proto : "",
		proto != nil ? "\r\n" : "");
}

/* one frame to the browser: unmasked, FIN, in one write */
int
wssend(int op, uchar *data, long n)
{
	uchar *b;
	int h, r;

	if(n < 0 || n > Wsmaxframe || (b = malloc(4+n)) == nil)
		return -1;
	b[0] = 0x80 | op;
	if(n < 126){
		b[1] = n;
		h = 2;
	}else{
		b[1] = 126;
		b[2] = n>>8;
		b[3] = n;
		h = 4;
	}
	if(n > 0)
		memmove(b+h, data, n);
	r = write(1, b, h+n) == h+n ? 0 : -1;
	free(b);
	return r;
}

/* a close frame with its status code (RFC 6455 7.4) */
int
wsclose(int code)
{
	uchar b[2];

	b[0] = code>>8;
	b[1] = code;
	return wssend(Wsclose, b, 2);
}

/* one frame from the browser: masked, FIN, at most max bytes; its opcode, -1 at an end */
int
wsread(uchar *p, long max, long *np)
{
	uchar h[8], mask[4];
	long n, i;
	int op;

	if(readn(0, h, 2) != 2)
		return -1;
	op = h[0] & 0x0F;
	if((h[0] & 0x80) == 0 || (h[0] & 0x70) != 0 || (h[1] & 0x80) == 0)
		return -1;	/* a fragment, an extension's bits, not masked */
	n = h[1] & 0x7F;
	if(n == 126){
		if(readn(0, h+2, 2) != 2)
			return -1;
		n = h[2]<<8 | h[3];
	}else if(n == 127)
		return -1;
	if(n > max || readn(0, mask, 4) != 4 || readn(0, p, n) != n)
		return -1;
	for(i = 0; i < n; i++)
		p[i] ^= mask[i%4];
	*np = n;
	return op;
}

/* the browser's address: $remote (the caller's), else the connection's ($net/remote: aux/listen's) */
char*
wsremote(void)
{
	static char buf[128];
	char *a, *p;
	int fd, n;

	if((a = getenv("remote")) == nil && (p = getenv("net")) != nil){
		a = smprint("%s/remote", p);
		n = -1;
		if((fd = open(a, OREAD)) >= 0){
			n = read(fd, buf, sizeof buf - 1);
			close(fd);
		}
		free(a);
		a = nil;
		if(n > 0){
			buf[n] = 0;
			a = buf;
		}
	}
	if(a == nil)
		return "-";
	a[strcspn(a, " \t\n")] = 0;
	return *a ? a : "-";
}
