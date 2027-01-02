#include "config/config_types.h"
#include "scripting/plugin_source_paths.h"
#include "tests/test_check.h"

#include <cstdlib>
#include <filesystem>
#include <string>

int main() {
  ::setenv("LUMENDE_STATE_HOME", "/tmp/lumende-path-test-state", 1);
  ::setenv("LUMENDE_DATA_HOME", "/tmp/lumende-path-test-data", 1);

  const PluginSourceConfig gitSource{
      .kind = PluginSourceKind::Git,
      .name = "official",
      .location = "https://example.invalid/plugins.git",
  };
  const PluginSourceConfig pathSource{
      .kind = PluginSourceKind::Path,
      .name = "dev",
      .location = "~/dev/lumende-plugins",
  };

  const std::filesystem::path stateRoot = "/tmp/lumende-path-test-state/lumende";
  TEST_CHECK(
      scripting::plugin_paths::localSourceRoot()
      == std::filesystem::path("/tmp/lumende-path-test-data/lumende/plugins")
  );
  TEST_CHECK(scripting::plugin_paths::sourceStorageRoot(gitSource) == stateRoot / "plugins/sources/official");
  TEST_CHECK(scripting::plugin_paths::gitRepoRoot(gitSource) == stateRoot / "plugins/sources/official/repo");
  TEST_CHECK(scripting::plugin_paths::gitMaterializedRoot(gitSource) == stateRoot / "plugins/materialized/official");
  TEST_CHECK(scripting::plugin_paths::registryRoot(gitSource) == stateRoot / "plugins/materialized/official");
  TEST_CHECK(isDefaultPluginSourceName("official"));
  TEST_CHECK(isDefaultPluginSourceName("community"));
  TEST_CHECK(!isDefaultPluginSourceName("dev"));
  // Path source registry root expands the user path
  TEST_CHECK(scripting::plugin_paths::registryRoot(pathSource).string().ends_with("/dev/lumende-plugins"));
  TEST_CHECK(scripting::plugin_paths::pathIsInside("/tmp/lumende/a/b", "/tmp/lumende"));
  // Parent path must not count as inside itself
  TEST_CHECK(!scripting::plugin_paths::pathIsInside("/tmp/lumende", "/tmp/lumende"));
  // Sibling prefix must not count as inside parent
  TEST_CHECK(!scripting::plugin_paths::pathIsInside("/tmp/lumende-other/a", "/tmp/lumende"));

  return 0;
}
