// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef FUXI_BUTTONS_CORE_H
#define FUXI_BUTTONS_CORE_H
#include <stdint.h>
// Independent debounce per key: another held key cannot postpone a release.
// Symmetric press/release debounce (count >= 2) plus a brief post-release dead-time
// on Power (i == 0, 50 ticks = 200 ms at 4 ms poll) so switch bounce cannot re-wake.
struct FuxiButtonsState { uint32_t stable, candidate; uint8_t count[3], held[3], cooldown[3], errors; };
static inline uint32_t fuxi_buttons_decode(uint8_t pon,uint8_t gpio) {
 return ((pon&0x80)?2u:0u)|((pon&0x40)?8u:0u)|((gpio&1)?0u:4u);
}
static inline uint32_t fuxi_buttons_sample(FuxiButtonsState *s,uint32_t raw,bool valid,uint32_t latched=0) {
 if(!valid) {
  if(s->errors<3)++s->errors;
  if(s->errors==3){s->stable=0;s->candidate=0;for(unsigned i=0;i<3;++i)s->count[i]=s->held[i]=s->cooldown[i]=0;}
  return s->stable;
 }
 s->errors=0;
 raw |= latched & ~s->stable & 0xe;
 for(unsigned i=0;i<3;++i){
  const uint32_t bit=2u<<i;
  if(s->cooldown[i]>0)--s->cooldown[i];
  if((raw&bit)!=(s->candidate&bit)){s->candidate=(s->candidate&~bit)|(raw&bit);s->count[i]=1;}
  else if(s->count[i]<2)++s->count[i];
  // Power (i == 0) asserts on 1st sample (0 ms extra delay, relying on PMK8550 PON HW debounce)
  // with 3-tick (12 ms) hold floor and 4-tick (16 ms) post-release cooldown; Volume uses 2 samples.
  if((s->stable&bit) && s->held[i]<3)++s->held[i];
  if(raw&bit){
   const uint8_t needPress = (i == 0) ? 1u : 2u;
   if(!(s->stable&bit) && s->count[i]>=needPress && s->cooldown[i]==0){s->stable|=bit;s->held[i]=0;}
  }
  else if(s->stable&bit){
   if(s->count[i]>=2 && s->held[i]>=3){
    s->stable&=~bit;
    if(i==0)s->cooldown[i]=4;
   }
  }
 }
 return s->stable;
}
#endif
