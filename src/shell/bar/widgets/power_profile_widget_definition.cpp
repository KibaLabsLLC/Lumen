#include "shell/bar/widgets/power_profile_widget_definition.h"

const lumende::bar::WidgetDefinition<std::monostate>& powerProfileWidgetDefinition() {
  static const lumende::bar::WidgetDefinition<std::monostate> definition{
      .type = "power_profile",
  };
  return definition;
}
