#include <u.h>
#include <libc.h>
#include <fcall.h>

enum { Maxmsg=1024*1024 };
typedef struct Count Count;
struct Count {
	uvlong messages, bytes;
};
static Count requests[256], replies[256];

static void
relay(int from, int to, Count *counts)
{
	uchar *buf;
	int n;

	buf=malloc(Maxmsg);
	if(buf==nil)
		sysfatal("allocate message buffer: %r");
	while((n=read9pmsg(from,buf,Maxmsg))>0){
		if(n<7 || write(to,buf,n)!=n)
			sysfatal("relay message: %r");
		counts[buf[4]].messages++;
		counts[buf[4]].bytes+=n;
	}
	if(n<0)
		sysfatal("read message: %r");
	free(buf);
}

void
main(int argc, char **argv)
{
	int srv, post, p[2], pid, i;

	if(argc!=3)
		sysfatal("usage: trace9p /srv/server /srv/trace");
	if((srv=open(argv[1],ORDWR))<0 || pipe(p)<0 ||
	   (post=create(argv[2],OWRITE|OEXCL,0600))<0 || fprint(post,"%d",p[0])<0)
		sysfatal("start relay: %r");
	close(post);
	switch(rfork(RFPROC|RFFDG|RFNOWAIT)){
	case -1:
		sysfatal("fork relay: %r");
	case 0:
		break;
	default:
		exits(nil);
	}
	close(p[0]);
	pid=rfork(RFPROC|RFMEM|RFFDG|RFNOWAIT);
	if(pid<0)
		sysfatal("fork reply relay: %r");
	if(pid==0){
		relay(srv,p[1],replies);
		exits(nil);
	}
	relay(p[1],srv,requests);
	postnote(PNPROC,pid,"kill");
	for(i=0;i<256;i++){
		if(requests[i].messages)
			print("9P,request,%d,%llud,%llud\n",i,requests[i].messages,requests[i].bytes);
		if(replies[i].messages)
			print("9P,reply,%d,%llud,%llud\n",i,replies[i].messages,replies[i].bytes);
	}
	print("9P-END\n");
	exits(nil);
}
