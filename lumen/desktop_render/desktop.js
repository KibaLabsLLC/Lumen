// The shelf clock shows the current time, formatted the way the shell formats
// it: base::TimeFormatTimeOfDayWithHourClockType with kKeepAmPm
// (ash/system/unified/unified_system_tray.cc), which is a localized 12-hour
// clock with AM/PM.
const clock = document.getElementById("clock");

function updateClock() {
  clock.textContent = new Intl.DateTimeFormat(undefined, {
    hour: "numeric",
    minute: "2-digit",
    hour12: true,
  }).format(new Date());
}

updateClock();
// TimeView refreshes itself when the minute rolls over.
setInterval(updateClock, 1000);

// The tray icons are vectors traced by the shell and tinted from the color
// provider (TrayItemView paints them with `cros.sys.on-surface`). Inline the
// converted sources so CSS can tint them the same way.
async function inlineIcon(element) {
  const source = element.dataset.icon;
  const response = await fetch(source);
  element.innerHTML = await response.text();

  // battery_image_source.cc draws the charge level into kDefaultFillRect
  // (7, 6, 6, 10) of the 20 dp battery icon, in the foreground color. A full
  // battery fills the whole rect, which is the state drawn here.
  if (element.dataset.chargeRect) {
    const [x, y, width, height] = element.dataset.chargeRect.split(",");
    element.querySelector("svg").insertAdjacentHTML(
      "beforeend",
      `<rect x="${x}" y="${y}" width="${width}" height="${height}" fill="currentColor"/>`,
    );
  }
}

for (const element of document.querySelectorAll(".status-area__icon[data-icon]")) {
  inlineIcon(element);
}
