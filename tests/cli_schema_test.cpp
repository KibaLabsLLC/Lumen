#include "cli/schema_msg.h"
#include "tests/test_check.h"
#include "theme/builtin_palettes.h"
#include "theme/scheme.h"

#include <algorithm>
#include <cstdlib>
#include <string_view>

namespace {

  const lumende::cli::Command& child(const lumende::cli::Command& command, std::string_view name) {
    const auto it = std::ranges::find(command.subcommands, name, &lumende::cli::Command::name);
    TEST_CHECK(it != command.subcommands.end());
    return *it;
  }

} // namespace

int main() {
  const lumende::cli::Command* colorSchemeSet = lumende::cli::findMsgCommand("color-scheme-set");
  TEST_CHECK(colorSchemeSet != nullptr);

  const auto& builtin = child(*colorSchemeSet, "builtin");
  TEST_CHECK(builtin.positionals.size() == 1);
  const auto palettes = lumende::theme::builtinPalettes();
  TEST_CHECK(builtin.positionals.front().choices.size() == palettes.size());
  for (std::size_t i = 0; i < palettes.size(); ++i) {
    TEST_CHECK(builtin.positionals.front().choices[i] == palettes[i].name);
  }

  const auto& wallpaper = child(*colorSchemeSet, "wallpaper");
  TEST_CHECK(wallpaper.positionals.size() == 1);
  TEST_CHECK(wallpaper.positionals.front().choices.size() == lumende::theme::kSchemeNames.size());
  for (std::size_t i = 0; i < lumende::theme::kSchemeNames.size(); ++i) {
    const std::string_view name = lumende::theme::kSchemeNames[i];
    TEST_CHECK(wallpaper.positionals.front().choices[i] == name);
    const auto parsed = lumende::theme::schemeFromString(name);
    TEST_CHECK(parsed.has_value());
    TEST_CHECK(lumende::theme::schemeToString(*parsed) == name);
  }

  return EXIT_SUCCESS;
}
