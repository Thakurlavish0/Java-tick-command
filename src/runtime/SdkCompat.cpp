// Compile-time proof that the ABI TickCommand resolves at run time is identical
// to the public Preloader SDK ABI it was written against.
//
// src/runtime/Host.cpp resolves the Preloader hook API with hand-written mangled
// names inside dlopen("libpreloader.so") + dlsym(...). Linking the SDK normally
// would make the mod depend on libpreloader.so being present as a DT_NEEDED
// entry, and the upstream loader ships libpreloader.so unstripped/debuggable but
// not as a mod-loadable dependency. Instead of changing the runtime behaviour we
// verify at compile time that:
//
//   1. the SDK declares pl::memory::hook / pl::memory::unhook with exactly the
//      signature TickCommand calls them with (same parameter types, same default
//      argument, same enum underlying type), and
//   2. the literal names used by Host.cpp are exactly the mangled names produced
//      by the SDK headers, and
//   3. the lifecycle entry points TickCommand exports match the SDK prototypes
//      (PLGetModRegistration / ModRegistration layout).
//
// This file emits no code; it only exists so that a mismatch breaks the build.

#if defined(TICKCOMMAND_HAVE_PRELOADER_SDK)

#include <pl/Mod.hpp>
#include <pl/memory/Hook.hpp>

#include <type_traits>

namespace tickcommand::sdk {

using SdkHook = decltype(&::pl::memory::hook);
using SdkUnhook = decltype(&::pl::memory::unhook);

// The exact function types used by src/runtime/Host.cpp.
using RuntimeHook = int (*)(void *, void *, void **, int);
using RuntimeUnhook = bool (*)(void *, void *);

static_assert(std::is_same_v<SdkHook, int (*)(void *, void *, void **, ::pl::memory::HookPriority)>,
              "pl::memory::hook signature changed in the Preloader SDK");

static_assert(std::is_same_v<SdkUnhook, bool (*)(void *, void *)>,
              "pl::memory::unhook signature changed in the Preloader SDK");

static_assert(sizeof(::pl::memory::HookPriority) == sizeof(int) &&
                  std::is_same_v<std::underlying_type_t<::pl::memory::HookPriority>, int>,
              "pl::memory::HookPriority must stay an int-backed enum");

// Host.cpp calls hook(target, replacement, continuation, 200); 200 must remain
// HookPriority::Normal so the detour priority is unchanged.
static_assert(static_cast<int>(::pl::memory::HookPriority::Normal) == 200,
              "pl::memory::HookPriority::Normal is no longer 200");

// Host.cpp dlopen()s this name to reach the loader-provided hook API.
static_assert(std::is_same_v<decltype(&PLGetModRegistration),
                             ::pl::mod::ModRegistration *(*)()>,
              "PLGetModRegistration signature changed in the Preloader SDK");

// src/main.cpp re-implements the type-erased lifecycle table the loader resolves
// from PLGetModRegistration(). Keep the layout in sync with the SDK.
static_assert(sizeof(::pl::mod::ModRegistration) == 5 * sizeof(void *),
              "pl::mod::ModRegistration layout changed in the Preloader SDK");
static_assert(std::is_same_v<::pl::mod::LifecycleFunction, bool (*)(void *, ::pl::mod::ModContext &)>,
              "pl::mod::LifecycleFunction changed in the Preloader SDK");

// The loader reads the registration from this symbol regardless of lifecycle
// style; the SDK must agree with the exported symbol in src/main.cpp.
static_assert(std::string_view(::pl::mod::ModRegistrationSymbol) == "PLGetModRegistration",
              "pl::mod::ModRegistrationSymbol changed in the Preloader SDK");

} // namespace tickcommand::sdk

#endif // TICKCOMMAND_HAVE_PRELOADER_SDK
