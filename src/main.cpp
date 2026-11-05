#include "runtime/Runtime.hpp"
#include <jni.h>

namespace pl::mod { class ModContext; }

extern "C" __attribute__((visibility("default")))
bool PLMod_Load(JavaVM*, const void*) { return tickcommand::Runtime::get().load(); }

extern "C" __attribute__((visibility("default")))
bool PLMod_Enable() { return tickcommand::Runtime::get().enable(); }

extern "C" __attribute__((visibility("default")))
bool PLMod_Disable() { return tickcommand::Runtime::get().disable(); }

extern "C" __attribute__((visibility("default")))
bool PLMod_Unload() { return tickcommand::Runtime::get().unload(); }

namespace {
struct Registration {
    void* instance;
    bool (*load)(void*, pl::mod::ModContext&);
    bool (*enable)(void*, pl::mod::ModContext&);
    bool (*disable)(void*, pl::mod::ModContext&);
    bool (*unload)(void*, pl::mod::ModContext&);
};
bool cppLoad(void*, pl::mod::ModContext&) { return PLMod_Load(nullptr, nullptr); }
bool cppEnable(void*, pl::mod::ModContext&) { return PLMod_Enable(); }
bool cppDisable(void*, pl::mod::ModContext&) { return PLMod_Disable(); }
bool cppUnload(void*, pl::mod::ModContext&) { return PLMod_Unload(); }
int identity;
Registration registration{&identity, cppLoad, cppEnable, cppDisable, cppUnload};
}

extern "C" __attribute__((visibility("default")))
Registration* PLGetModRegistration() { return &registration; }
