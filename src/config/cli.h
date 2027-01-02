#pragma once

namespace lumende::config {

  // Entry point for `lumende config <command> [options]`. Returns a process
  // exit code. Pure CLI helper; does not start Application or mutate live config.
  int runCli(int argc, char* argv[]);

} // namespace lumende::config
