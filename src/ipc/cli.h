#pragma once

namespace lumende::ipc {

  // Entry point for `lumende msg <command> [args...]`. Returns a process exit
  // code. Forwards the command to the running instance over the IPC socket.
  int runCli(int argc, char* argv[]);

} // namespace lumende::ipc
