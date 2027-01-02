#include "shell/bar/widgets/notification_widget_definition.h"

const lumende::bar::WidgetDefinition<NotificationWidget::Options>& notificationWidgetDefinition() {
  using lumende::bar::field;
  using Options = NotificationWidget::Options;

  static const lumende::bar::WidgetDefinition<Options> definition{
      .type = "notifications",
      .fields = {
          field<&Options::hideWhenNoUnread>({
              .key = "hide_when_no_unread",
          }),
      },
  };
  return definition;
}
