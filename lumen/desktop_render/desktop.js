// KibaOS mockup render clock values.
//
// The real shell formats the clock from base::Time::Now() in
// ash/system/top_bar/top_bar_widget.cc and the footer in
// ash/system/top_bar/control_center_view.cc. This reference render keeps the
// mockup's fixed 5:17 PM snapshot so CSS diffs stay stable.
const MOCKUP_TIME = "5:17 PM";
const MOCKUP_DATE = "Mon, Dec 22 • 5:17 PM";

for (const element of document.querySelectorAll(".js-clock")) {
  element.textContent = MOCKUP_TIME;
}

for (const element of document.querySelectorAll(".js-date")) {
  element.textContent = MOCKUP_DATE;
}
