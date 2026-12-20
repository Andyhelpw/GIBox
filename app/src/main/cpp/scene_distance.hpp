#pragma once
#include "runtime.hpp"
#include <array>
#include <atomic>
#include <cmath>
#include <utility>

namespace ms::sceneDistance {
inline int percent(double value){
 return value>=100&&value<=2000&&std::floor(value)==value?int(value):100;
}

// GetLayerLoadRatio may also run on streaming jobs. Scale its final result
// only for visual layers in JFEAIOCEPIE, preserving the game's own modifiers.
inline std::atomic<bool> installed{false};
inline std::atomic<int> loadPercent{100};
inline float loadRatio(int32_t type,float original){
 switch(type){
  case 1: // Terrain
  case 2: // StaticModel
  case 3: // StoneModel
  case 4: // DynamicModel
  case 7: // VeryHighModel
  case 9: // TreeModel
   break;
  default:return original;
 }
 const int scale=loadPercent.load(std::memory_order_relaxed);
 if(scale==100||!(original>0))return original;
 const float result=original*(scale/100.f);
 return std::isfinite(result)?result:original;
}

// The other distance getters are inlined. Update the live SECTR_StreamingProfile
// on the Unity thread, keeping its reference alive until we restore the fields.
// Never modify layerLoadRatio (shared with physics), colliderLoadRadius, or LOD level.
class Override {
 struct Field {
  uintptr_t offset;
  float base=0,written=0;
  bool owned=false;
 };
 std::array<Field,3> fields{{{0x30},{0x40},{0x44}}}; // activation, layer HLOD, city/sector HLOD
 Ptr profile=0,native=0;
 uint32_t handle=0;
 int applied=100;

 public:
 void reset(Engine& e){
  loadPercent.store(100,std::memory_order_relaxed);
  if(!profile)return;
  if(load<Ptr>(profile+0x10)==native){
   for(auto& f:fields)if(f.owned&&load<float>(profile+f.offset)==f.written)
    store<float>(profile+f.offset,f.base);
  }
  profile=native=0;
  applied=100;
  for(auto& f:fields)f.owned=false;
  e.call<void>(abi::unpin,std::exchange(handle,0));
 }

 // True on a transition, for one diagnostic per profile or slider change.
 bool update(Engine& e,int requested){
  if(requested==100||!abi::streamingProfileSlot||!installed.load(std::memory_order_acquire)){
   if(!profile)return false;
   reset(e);
   return true;
  }
  const Ptr root=load<Ptr>(e.base+abi::at(abi::manager));
  const Ptr current=root?load<Ptr>(root+abi::streamingProfileSlot):0;
  const Ptr object=current?load<Ptr>(current+0x10):0;
  if(profile&&(current!=profile||object!=native))reset(e);
  if(!object)return false;
  if(!profile){
   handle=e.call<uint32_t>(abi::pin,current,2,Ptr(0));
   if(!handle)return false;
   profile=current;
   native=object;
  }
  for(auto& f:fields){
   const float value=load<float>(profile+f.offset);
   // A quality change can rewrite just one field on the same profile.
   if(!f.owned||value!=f.written)f.base=value;
   const float scaled=f.base*(requested/100.f);
   f.owned=f.base>0&&std::isfinite(scaled);
   if(!f.owned)continue;
   if(value!=scaled)store<float>(profile+f.offset,scaled);
   f.written=scaled;
  }
  if(applied==requested)return false;
  applied=requested;
  loadPercent.store(applied,std::memory_order_relaxed);
  return true;
 }
};
}
