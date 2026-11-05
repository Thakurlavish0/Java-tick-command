#include "Host.hpp"
#include "Log.hpp"
#include <dlfcn.h>

namespace tickcommand {
bool Host::connect() {
    if (hook && unhook) return true;
    handle = dlopen("libpreloader.so", RTLD_NOW | RTLD_NOLOAD);
    if (!handle) { log(ANDROID_LOG_ERROR, "libpreloader.so unavailable: %s", dlerror()); return false; }
    hook = reinterpret_cast<Hook>(dlsym(handle, "_ZN2pl6memory4hookEPvS1_PS1_NS0_12HookPriorityE"));
    unhook = reinterpret_cast<Unhook>(dlsym(handle, "_ZN2pl6memory6unhookEPvS1_"));
    if (hook && unhook) { log(ANDROID_LOG_INFO, "preloader hook API connected"); return true; }
    log(ANDROID_LOG_ERROR, "preloader hook API exports unavailable");
    dlclose(handle);
    handle = nullptr;
    hook = nullptr;
    unhook = nullptr;
    return false;
}

bool Host::install(void* target, void* replacement, void** continuation) {
    if (!target || !replacement || !continuation || !hook || !unhook) return false;
    for (const auto& entry : entries)
        if (entry.target == target && entry.replacement == replacement) return true;
    const auto result = hook(target, replacement, continuation, 200);
    if (result != 0) { log(ANDROID_LOG_ERROR, "hook failed target=%p replacement=%p result=%d", target, replacement, result); return false; }
    entries.push_back({target, replacement});
    log(ANDROID_LOG_INFO, "hook installed target=%p continuation=%p", target, *continuation);
    return true;
}

bool Host::removeAll() {
    bool complete = true;
    for (auto index = entries.size(); index > 0; --index) {
        const auto entry = entries[index - 1];
        if (unhook(entry.target, entry.replacement)) entries.erase(entries.begin() + index - 1);
        else complete = false;
    }
    if (complete && handle) {
        dlclose(handle);
        handle = nullptr;
        hook = nullptr;
        unhook = nullptr;
    }
    return complete;
}
}
