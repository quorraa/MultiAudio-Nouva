#pragma once
#include "platform.hpp"

namespace nouva {
struct Options {
    fs::path settings;
    fs::path legacy;
    bool tray = false;
    bool setup = false;
    bool quit = false;
};
int runWidget(const Options& options);
}
