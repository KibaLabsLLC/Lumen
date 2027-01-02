#include "shell/bar/widgets/caffeine_widget_definition.h"

const lumende::bar::WidgetDefinition<std::monostate>& caffeineWidgetDefinition() {
  static const lumende::bar::WidgetDefinition<std::monostate> definition{
      .type = "caffeine",
  };
  return definition;
}
