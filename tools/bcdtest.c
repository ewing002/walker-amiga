/* exhaustive check of rt_abcd/rt_sbcd/rt_nbcd on valid BCD operands against decimal arithmetic */
#include "../src/rt/rt.h"
#include <stdio.h>
volatile int rt_irq_pending;
uint32_t hw_read8(uint32_t a){return 0;} uint32_t hw_read16(uint32_t a){return 0;}
void hw_write8(uint32_t a,uint32_t v){} void hw_write16(uint32_t a,uint32_t v){}
void rt_poll(void){} void rt_trap(int n,uint32_t r){} void rt_rte(void){} void rt_stop(void){} void rt_reset(void){}
static int dec(int b){return (b>>4)*10+(b&15);} static int bcd(int v){return ((v/10)<<4)|(v%10);}
int main(void){
    int bad=0, n=0;
    for(int d=0;d<100;d++) for(int s=0;s<100;s++) for(int x=0;x<2;x++) for(int z=0;z<2;z++){
        int sum=d+s+x, exp=bcd(sum%100), c=sum>=100;
        fX=x; fZ=z; uint32_t r=rt_abcd(bcd(d),bcd(s)); n++;
        if((int)r!=exp||(int)fC!=c||(int)fX!=c||(int)fZ!=(exp?0:z)){ if(bad++<5) printf("abcd %d+%d+%d: %02x C%d Z%d\n",d,s,x,r,fC,fZ); }
        int dif=d-s-x; exp=bcd((dif+200)%100); c=dif<0;
        fX=x; fZ=z; r=rt_sbcd(bcd(d),bcd(s)); n++;
        if((int)r!=exp||(int)fC!=c||(int)fX!=c||(int)fZ!=(exp?0:z)){ if(bad++<5) printf("sbcd %d-%d-%d: %02x C%d Z%d\n",d,s,x,r,fC,fZ); }
        if(s==0){ dif=-d-x; exp=bcd((dif+200)%100); c=(d+x)!=0;
          fX=x; fZ=z; r=rt_nbcd(bcd(d)); n++;
          if((int)r!=exp||(int)fC!=c||(int)fX!=c||(int)fZ!=(exp?0:z)){ if(bad++<5) printf("nbcd %d-%d: %02x C%d Z%d\n",d,x,r,fC,fZ); } }
    }
    printf("%d cases, %d bad\n",n,bad); return bad!=0;
}
