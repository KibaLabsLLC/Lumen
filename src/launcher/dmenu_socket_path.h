#pragma once

#include <string>

namespace lumende::launcher {

  struct DmenuSocketPathResult {
    std::string path;
    std::string error;
  };

  DmenuSocketPathResult resolveDmenuSocketPath();

} // namespace lumende::launcher
