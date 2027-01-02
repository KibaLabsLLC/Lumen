#pragma once

#include "core/application_identity.h"

// The shell's library identity: ~/.config/lumende, lumende.log, LUMENDE_* environment variables.
inline ApplicationIdentity shellApplicationIdentity() { return {.name = "lumende", .envPrefix = "LUMENDE"}; }
