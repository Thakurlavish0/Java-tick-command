#pragma once

namespace tickcommand {
enum class CommandInjection { Added, Existing, Repeated, Invalid };
CommandInjection injectCommands(void* packet);
}
