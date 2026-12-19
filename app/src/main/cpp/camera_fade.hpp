#pragma once
#include <atomic>
#include <cstdint>
#include <string>
namespace ms::cameraFade {
enum class Mode { Original, Disabled };
inline std::atomic<Mode> mode{Mode::Original};
inline std::atomic<bool> intercepted{false};
// Treat the removed conditional mode as enabled until the user next changes the switch.
inline Mode fromName(const std::string& name){return name=="disabled"||name=="look_up"?Mode::Disabled:Mode::Original;}
inline float adjust(uintptr_t,float requested){
 if(mode.load(std::memory_order_relaxed)!=Mode::Disabled)return requested;
 if(requested<1.f&&!intercepted.load(std::memory_order_relaxed))intercepted.store(true,std::memory_order_relaxed);
 return 1.f;
}
}
