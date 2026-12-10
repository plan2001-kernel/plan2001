/*
 * ws - a server's end of one WebSocket (RFC 6455), shared by aux/etherws
 * and aux/ws9p: the request (read here, or rc-httpd's with -r), its
 * headers, the handshake and the frames.  The connection is fd 0 and 1.
 * From the browser only masked frames with FIN (no fragments); to it
 * unmasked frames with FIN, each one write (two procs' frames do not
 * mix).  A frame's payload is at most 65535 bytes (no 64-bit lengths).
 */

enum {
	Wsmaxhdr	= 8192,
	Wsmaxframe	= 65535,

	/* opcodes */
	Wstext	= 1,
	Wsbinary	= 2,
	Wsclose	= 8,
	Wsping	= 9,
	Wspong	= 10,
};

void	wsreply(char *status);
char*	wsreadhdr(void);
char*	wshttpdhdr(void);
char*	wsheader(char *hdr, char *name);
char*	wspath(char *hdr);
int	wshasproto(char *hdr, char *proto);
void	wsaccept(char *hdr, char *proto);
int	wssend(int op, uchar *data, long n);
int	wsclose(int code);
int	wsread(uchar *p, long max, long *np);
char*	wsremote(void);
