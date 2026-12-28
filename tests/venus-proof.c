// Single device V4L2 mem-to-mem H.264 smoke test. Synthetic luma bars, no camera or network.
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <poll.h>
#include <linux/videodev2.h>
#define W 384
#define H 256
#define OUT V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE
#define CAP V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE
#define AVC V4L2_PIX_FMT_H264
#define YUV V4L2_PIX_FMT_NV12
#define N 10
static int fd;
static void stop(const char *p){perror(p);exit(1);}
#define OK(c) do {if(!(c)){fprintf(stderr,"line %d: ",__LINE__);stop(#c);}}while(0)
#define CALL(i,p) OK(ioctl(fd,i,p)>=0)
struct bufset {int type,n; void *ptr[64]; unsigned len[64];};
static struct bufset in,out;
static unsigned char data[16][512*1024]; static int sz[16],ns;
static const char *video_device(const char *role) {
    static char path[100];
    char name[100];
    for (int n=0;n<32;n++) {
        snprintf(path,sizeof path,"/sys/class/video4linux/video%d/name",n);
        FILE *f=fopen(path,"r");
        if (!f) continue;
        int match = fgets(name,sizeof name,f) && !strncmp(name,role,strlen(role)) && name[strlen(role)]=='\n';
        fclose(f);
        if (match) {
            snprintf(path,sizeof path,"/dev/video%d",n);
            return path;
        }
    }
    fprintf(stderr,"No device: %s\n",role);
    exit(1);
}
static void begin(const char *node) {
    fd=open(node,O_RDWR|O_NONBLOCK); OK(fd>=0);
    struct v4l2_capability c={0}; CALL(VIDIOC_QUERYCAP,&c);
    printf("%s driver=%s card=%s\n",node,c.driver,c.card);
    OK(strstr((char*)c.driver,"venus")||strstr((char*)c.card,"venus"));
    memset(&in,0,sizeof(in));memset(&out,0,sizeof(out));
}
static void fmt(int type,unsigned code) {
    struct v4l2_format f={.type=type}; struct v4l2_pix_format_mplane *p=&f.fmt.pix_mp;
    p->pixelformat=code;p->width=W;p->height=H;p->field=V4L2_FIELD_NONE;p->num_planes=1;
    CALL(VIDIOC_S_FMT,&f);
    printf("queue %d %.4s %ux%u stride=%u alloc=%u\n",type,(char*)&p->pixelformat,p->width,p->height,p->plane_fmt[0].bytesperline,p->plane_fmt[0].sizeimage);
    OK(p->pixelformat==code && p->width==W && p->height==H && p->num_planes==1);
    if(code==YUV) OK(p->plane_fmt[0].bytesperline==W);
}
static void allocq(struct bufset *q,int type,int n) {
    struct v4l2_requestbuffers r={.type=type,.count=n,.memory=V4L2_MEMORY_MMAP};
    printf("request buffers queue=%d count=%d\n",type,n);CALL(VIDIOC_REQBUFS,&r); OK(r.count>=n && r.count<=64); q->n=r.count;q->type=type;
    for(int i=0;i<q->n;i++) {
        struct v4l2_plane p={0};
        struct v4l2_buffer b={.type=type,.index=i,.memory=V4L2_MEMORY_MMAP,.m.planes=&p,.length=1};
        CALL(VIDIOC_QUERYBUF,&b);q->len[i]=p.length;
        q->ptr[i]=mmap(NULL,p.length,PROT_READ|PROT_WRITE,MAP_SHARED,fd,p.m.mem_offset);
        OK(q->ptr[i]!=MAP_FAILED);
    }
}
static void enqueue(struct bufset *q,int i,int len) {
    struct v4l2_plane p={.length=q->len[i],.bytesused=len};
    struct v4l2_buffer b={.type=q->type,.index=i,.memory=V4L2_MEMORY_MMAP,.m.planes=&p,.length=1};
    b.timestamp.tv_usec=33333*(i+1); CALL(VIDIOC_QBUF,&b);
}
static void runq(struct bufset *q){CALL(VIDIOC_STREAMON,&q->type);}
static void endq(struct bufset *q){
    ioctl(fd,VIDIOC_STREAMOFF,&q->type);
    for(int i=0;i<q->n;i++) munmap(q->ptr[i],q->len[i]);
}
static void waitio(int mode){
    struct pollfd p={.fd=fd,.events=mode}; int n=poll(&p,1,5000);
    if(n!=1 || !(p.revents&mode)){fprintf(stderr,"wait failed mode=%x ready=%x n=%d\n",mode,p.revents,n);exit(2);}
}
static unsigned char *take(struct bufset *q,int *len,int *idx){
    waitio(POLLIN);
    struct v4l2_plane p={0};
    struct v4l2_buffer b={.type=q->type,.memory=V4L2_MEMORY_MMAP,.m.planes=&p,.length=1};
    CALL(VIDIOC_DQBUF,&b);OK(b.index<q->n && !(b.flags&V4L2_BUF_FLAG_ERROR));
    OK(p.bytesused<=q->len[b.index] && p.bytesused>p.data_offset);
    *len=p.bytesused-p.data_offset;*idx=b.index;
    return (unsigned char *)q->ptr[b.index]+p.data_offset;
}
static void encode(void){
    begin(video_device("qcom-venus-encoder"));
    fmt(OUT,YUV);fmt(CAP,AVC); struct v4l2_streamparm sp={.type=OUT}; sp.parm.output.timeperframe=(struct v4l2_fract){1,30}; CALL(VIDIOC_S_PARM,&sp);
    allocq(&out,CAP,N+2);allocq(&in,OUT,N);
    for(int i=0;i<out.n;i++) enqueue(&out,i,0);
    for(int i=0;i<N;i++){
        unsigned char *p=in.ptr[i]; OK(in.len[i]>=W*H*3/2);memset(p,128,in.len[i]);
        for(int y=0;y<H;y++){
            memset(p+y*W,32+i,W/2);memset(p+y*W+W/2,212-i,W/2);
        }
        enqueue(&in,i,W*H*3/2);
    }
    runq(&in);runq(&out);
    int has_idr=0,has_sps=0;
    for(int i=0;i<8;i++){
        int n,k;unsigned char *p=take(&out,&n,&k); OK(n<=sizeof(data[i]));
        memcpy(data[ns],p,n);sz[ns++]=n;
        printf("chunk %d (%d bytes) H264 NAL",i,n);
        for(int j=0;j+3<n;j++) if(!p[j]&&!p[j+1]&&p[j+2]==1){
            unsigned t=p[j+3]&31;printf(" %u",t);has_idr|=t==5;has_sps|=t==7;
        }
        puts("");enqueue(&out,k,0);
    }
    endq(&in);endq(&out);close(fd); OK(has_sps && has_idr);
    puts("PASS hardware H264 encode produced SPS and IDR");
}
static void decode(void) {
    begin(video_device("qcom-venus-decoder"));
    struct v4l2_event_subscription sub={.type=V4L2_EVENT_SOURCE_CHANGE};
    CALL(VIDIOC_SUBSCRIBE_EVENT,&sub);
    fmt(OUT,AVC);
    allocq(&in,OUT,N);
    for(int i=0;i<ns;i++){
        OK(sz[i]<=in.len[i]);memcpy(in.ptr[i],data[i],sz[i]);enqueue(&in,i,sz[i]);
    }
    runq(&in);
    waitio(POLLPRI);
    struct v4l2_event ev={0}; CALL(VIDIOC_DQEVENT,&ev); OK(ev.type==V4L2_EVENT_SOURCE_CHANGE);
    struct v4l2_format f={.type=CAP}; CALL(VIDIOC_G_FMT,&f);
    printf("decoded format %.4s %ux%u\n",(char*)&f.fmt.pix_mp.pixelformat, f.fmt.pix_mp.width,f.fmt.pix_mp.height);
    OK(f.fmt.pix_mp.pixelformat==YUV && f.fmt.pix_mp.width==W && f.fmt.pix_mp.height==H);
    allocq(&out,CAP,16);
    for(int i=0;i<out.n;i++)enqueue(&out,i,0);
    runq(&out);
    int n,k;
    unsigned char *p=take(&out,&n,&k);OK(n>=W*H);
    long l=0,r=0;
    for(int y=0;y<H;y++) for(int x=0;x<W/2;x++){l+=p[y*W+x];r+=p[y*W+x+W/2];}
    l/=W*H/2;r/=W*H/2;
    printf("decoded %d bytes, luma left=%ld right=%ld\n",n,l,r);
    endq(&in);endq(&out);close(fd);
    OK(l>=22 && l<=52 && r>=190 && r<=224);
    puts("PASS hardware H264 decode matches original luma bars");
}
int main(void) {setbuf(stdout,NULL);alarm(22);encode();decode();return 0;}
