// Harness: per-module memory/CPU of the vfx-arm64 loader, no audio device. a64mem [-l] [-c secs] dir
#define _GNU_SOURCE
#include "a64load.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/resource.h>
static const char *BN[] = {"PRE","WAH","DST","AMP","NR","EQ","MOD","DLY","RVB"};
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e6+t.tv_nsec/1e3;}
static long minflt(void){struct rusage r;getrusage(RUSAGE_SELF,&r);return r.ru_minflt;}
// Rss/Pss/Locked (kB) of mappings >= 1 GB
static void arena(long *rss,long *pss,long *lck,int *nmap){
  FILE*f=fopen("/proc/self/smaps","r");char l[512];int big=0;*rss=*pss=*lck=0;*nmap=0;
  while(fgets(l,sizeof l,f)){
    unsigned long a,b;
    if(!strstr(l,"kB")&&strncmp(l,"VmFlags",7)&&sscanf(l,"%lx-%lx",&a,&b)==2){big=(b-a)>=(1UL<<30);if(big)(*nmap)++;continue;}
    long v;
    if(big&&sscanf(l,"Rss: %ld",&v)==1)*rss+=v;
    if(big&&sscanf(l,"Pss: %ld",&v)==1)*pss+=v;
    if(big&&sscanf(l,"Locked: %ld",&v)==1)*lck+=v;
  }
  fclose(f);
}
static long vmrss(void){FILE*f=fopen("/proc/self/status","r");char l[256];long v=0;while(fgets(l,sizeof l,f))if(sscanf(l,"VmRSS: %ld",&v)==1)break;fclose(f);return v;}
struct rec{uint8_t*d;uint32_t n;struct a64_info i;char path[300];};
static void fill(float*io,long b){for(int f=0;f<64;f++)io[2*f]=io[2*f+1]=0.4f*sinf(0.0301f*(float)(b*64+f))+0.1f*sinf(0.173f*(float)(b*64+f));}
static void knobs(const struct a64_info*i,float*hk,int top){memset(hk,0,A64_KNOBS*4);for(int k=0;k<i->nknobs;k++)hk[i->knob[k].idx]=top?i->knob[k].max:i->knob[k].def;}
int main(int argc,char**argv){
  int lock=0,secs=0;int a=1;
  for(;a<argc&&argv[a][0]=='-';a++){if(!strcmp(argv[a],"-l"))lock=1;else if(!strcmp(argv[a],"-c"))secs=atoi(argv[++a]);}
  const char*dir=argv[a];
  if(lock){if(mlockall(MCL_CURRENT|MCL_FUTURE|MCL_ONFAULT))perror("mlockall");}
  DIR*d=opendir(dir);struct dirent*e;struct rec*R=calloc(400,sizeof*R);int n=0;
  while((e=readdir(d))){size_t l=strlen(e->d_name);if(l>5&&!strcmp(e->d_name+l-5,".va64")){
    struct rec*r=&R[n];snprintf(r->path,sizeof r->path,"%s/%s",dir,e->d_name);FILE*f=fopen(r->path,"rb");fseek(f,0,SEEK_END);r->n=ftell(f);fseek(f,0,SEEK_SET);r->d=malloc(r->n);fread(r->d,1,r->n,f);fclose(f);
    if(a64_check(r->d,r->n,&r->i)){printf("BAD %s\n",r->path);continue;}n++;}}
  int cmp(const void*x,const void*y){const struct rec*p=x,*q=y;return p->i.block!=q->i.block?p->i.block-q->i.block:strcmp(p->i.name,q->i.name);}
  qsort(R,n,sizeof*R,cmp);
  printf("# %d modules, lock=%d, base VmRSS %ld kB\n",n,lock,vmrss());
  if(!secs){
    printf("%-3s %-22s %4s %8s %8s %7s %7s %6s %8s %8s %8s %7s %6s\n","blk","name","cost","load_ms","init_ms","ArRss","ArPss","ArLck","mean_us","worst_us","topworst","minflt","bad");
    for(int i=0;i<n;i++){struct rec*r=&R[i];float hk[A64_KNOBS],io[128];
      long f0=minflt();double t0=now();struct a64_module*m=a64_load(r->d,r->n);double tl=now()-t0;
      if(!m){printf("%-3s %-22s did not load\n",BN[r->i.block],r->i.name);continue;}
      knobs(&r->i,hk,0);t0=now();a64_init(m,hk,500);double ti=now()-t0;
      double tot=0,worst=0,topw=0;int bad=0;
      for(int b=0;b<4000;b++){
        if(b==2000){knobs(&r->i,hk,1);}
        fill(io,b);double s=now();a64_process(m,io,64,hk,1,500);double u=now()-s;
        if(b<2000){tot+=u;if(u>worst)worst=u;}else if(u>topw)topw=u;
        for(int k=0;k<128;k++)if(!(io[k]==io[k])||fabsf(io[k])>1e6f)bad++;}
      long rss,pss,lck;int nm;arena(&rss,&pss,&lck,&nm);
      printf("%-3s %-22s %4d %8.2f %8.2f %7ld %7ld %6ld %8.1f %8.1f %8.1f %7ld %6d\n",BN[r->i.block],r->i.name,r->i.cost,tl/1e3,ti/1e3,rss,pss,lck,tot/2000,worst,topw,minflt()-f0,bad);
      a64_free(m);}
  } else {
    // chain: per block the costliest (and the first) module, run in real time
    struct rec*pick[9]={0};
    for(int i=0;i<n;i++){int b=R[i].i.block;if(!pick[b]||R[i].i.cost>pick[b]->i.cost)pick[b]=&R[i];}
    struct a64_module*M[9];float hk[9][A64_KNOBS];long f0=minflt();double t0=now();
    for(int b=0;b<9;b++){M[b]=a64_load(pick[b]->d,pick[b]->n);knobs(&pick[b]->i,hk[b],0);a64_init(M[b],hk[b],500);printf("chain %s: %s (cost %d)\n",BN[b],pick[b]->i.name,pick[b]->i.cost);}
    printf("chain load %.1f ms, minflt %ld\n",(now()-t0)/1e3,minflt()-f0);
    long rss,pss,lck;int nm;arena(&rss,&pss,&lck,&nm);printf("after load: maps>=1GB %d, ArRss %ld kB, ArPss %ld, ArLck %ld, VmRSS %ld kB\n",nm,rss,pss,lck,vmrss());
    long nb=(long)secs*1000000/1333;double tot=0,worst=0;long over=0,late=0;float io[128];
    struct timespec ts;clock_gettime(CLOCK_MONOTONIC,&ts);
    for(long b=0;b<nb;b++){
      ts.tv_nsec+=1333000;if(ts.tv_nsec>=1000000000){ts.tv_sec++;ts.tv_nsec-=1000000000;}
      clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&ts,0);
      if(b==nb/2)for(int k=0;k<9;k++)knobs(&pick[k]->i,hk[k],1);
      fill(io,b);double s=now();for(int k=0;k<9;k++)a64_process(M[k],io,64,hk[k],1,500);double u=now()-s;
      tot+=u;if(u>worst)worst=u;if(u>1333)over++;
      if(b%(nb/6)==0&&b){arena(&rss,&pss,&lck,&nm);printf("  t=%lds ArRss %ld kB VmRSS %ld kB worst %.0f us\n",(long)(b*1333/1000000),rss,vmrss(),worst);}
    }
    arena(&rss,&pss,&lck,&nm);
    printf("chain %ld blocks: mean %.1f us worst %.1f us, >1333us: %ld; final ArRss %ld kB ArPss %ld ArLck %ld VmRSS %ld kB minflt %ld\n",nb,tot/nb,worst,over,rss,pss,lck,vmrss(),minflt()-f0);
  }
  return 0;}
