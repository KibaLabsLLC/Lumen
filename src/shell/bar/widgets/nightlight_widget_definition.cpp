#include "shell/bar/widgets/nightlight_widget_definition.h"

const lumende::bar::WidgetDefinition<std::monostate>& nightlightWidgetDefinition() {
  static const lumende::bar::WidgetDefinition<std::monostate> definition{
      .type = "nightlight",
  };
  return definition;
}
