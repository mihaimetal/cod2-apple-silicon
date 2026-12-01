// dis <thin-i386-macho> <addr|symbol> [count]  — disassemble with symbol annotation
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <capstone/capstone.h>
static uint8_t *img; static struct { uint32_t a; char *n; } *sy; static int ns;
static int cmp(const void *a, const void *b){ uint32_t x=*(uint32_t*)a,y=*(uint32_t*)b; return x<y?-1:x>y; }
static const char *nm(uint32_t a, uint32_t *off){ int lo=0,hi=ns-1,b=-1; while(lo<=hi){int m=(lo+hi)/2; if(sy[m].a<=a){b=m;lo=m+1;}else hi=m-1;} if(b<0)return "?"; *off=a-sy[b].a; return sy[b].n; }
int main(int argc,char**argv){
  int fd=open(argv[1],O_RDONLY); struct stat st; fstat(fd,&st);
  uint8_t *f=mmap(0,st.st_size,PROT_READ,MAP_PRIVATE,fd,0);
  img=calloc(1,0x3000000);
  struct mach_header *h=(void*)f; uint8_t *lc=(uint8_t*)(h+1); struct symtab_command *stc=0; struct dysymtab_command *dy=0; struct section *ss[32]; int nss=0;
  for(uint32_t i=0;i<h->ncmds;i++){ struct load_command *l=(void*)lc;
    if(l->cmd==LC_SEGMENT){struct segment_command*s=(void*)l; if(s->filesize && s->vmaddr+s->filesize<=0x3000000 && strcmp(s->segname,"__LINKEDIT")) memcpy(img+s->vmaddr,f+s->fileoff,s->filesize);}
    if(l->cmd==LC_SEGMENT){struct segment_command*s=(void*)l; struct section*sc=(void*)(s+1); for(uint32_t k=0;k<s->nsects;k++){uint32_t t=sc[k].flags&SECTION_TYPE; if(t==S_SYMBOL_STUBS||t==S_NON_LAZY_SYMBOL_POINTERS||t==S_LAZY_SYMBOL_POINTERS) ss[nss++]=&sc[k];}}
    if(l->cmd==LC_DYSYMTAB) dy=(void*)l;
    if(l->cmd==LC_SYMTAB) stc=(void*)l; lc+=l->cmdsize; }
  struct nlist *n=(void*)(f+stc->symoff); char *str=(char*)f+stc->stroff; sy=calloc(stc->nsyms+200000,sizeof*sy);
  for(uint32_t i=0;i<stc->nsyms;i++) if(!(n[i].n_type&N_STAB)&&(n[i].n_type&N_TYPE)==N_SECT){sy[ns].a=n[i].n_value; sy[ns].n=str+n[i].n_un.n_strx; ns++;}
  uint32_t *ind=(void*)(f+dy->indirectsymoff);
  for(int j=0;j<nss;j++){ uint32_t t=ss[j]->flags&SECTION_TYPE, es=t==S_SYMBOL_STUBS?ss[j]->reserved2:4;
    for(uint32_t k=0;k<ss[j]->size/es;k++){ uint32_t ix=ind[ss[j]->reserved1+k]; if(ix&(INDIRECT_SYMBOL_LOCAL|INDIRECT_SYMBOL_ABS)) continue;
      char *b=malloc(strlen(str+n[ix].n_un.n_strx)+8); sprintf(b,"%s%s",t==S_SYMBOL_STUBS?"@":"&",str+n[ix].n_un.n_strx); sy[ns].a=ss[j]->addr+k*es; sy[ns].n=b; ns++; }}
  qsort(sy,ns,sizeof*sy,cmp);
  uint32_t addr=0; if(argv[2][0]=='0'||(argv[2][0]>='1'&&argv[2][0]<='9')) addr=strtoul(argv[2],0,0); else for(int i=0;i<ns;i++) if(!strcmp(sy[i].n,argv[2])) addr=sy[i].a;
  int cnt=argc>3?atoi(argv[3]):40;
  csh cs; cs_open(CS_ARCH_X86,CS_MODE_32,&cs); cs_insn *ins;
  size_t k=cs_disasm(cs,img+addr,0x3000000-addr,addr,cnt,&ins);
  for(size_t i=0;i<k;i++){ uint32_t off=0; const char*s=nm(ins[i].address,&off);
    if(off==0) printf("%s:\n",s);
    printf("  %08llx  %-8s %s",ins[i].address,ins[i].mnemonic,ins[i].op_str);
    if(ins[i].op_str[0]=='0'&&ins[i].op_str[1]=='x'){uint32_t t=strtoul(ins[i].op_str,0,16),o=0; const char*ts=nm(t,&o); printf("   ; %s+0x%x",ts,o);}
    else { char *q=strstr(ins[i].op_str,"[0x"); if(q){uint32_t t=strtoul(q+1,0,16),o=0; const char*ts=nm(t,&o); if(o<4) printf("   ; [%s+0x%x]",ts,o);} }
    printf("\n"); }
}
