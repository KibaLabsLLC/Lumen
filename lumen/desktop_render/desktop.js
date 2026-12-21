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
  try {
    const response = await fetch(element.dataset.icon);
    if (!response.ok) {
      throw new Error(`${response.status} ${response.statusText}`);
    }
    element.innerHTML = await response.text();
  } catch (error) {
    // Keep the desktop usable when an icon is missing: the tray item stays an
    // empty box instead of leaving an unhandled rejection in the console.
    console.error(`Could not load ${element.dataset.icon}:`, error);
  }
}

for (const element of document.querySelectorAll(".status-area__icon[data-icon]")) {
  inlineIcon(element);
}

// ash::kibaos::AccentColors() in ash/style/kibaos_theme.cc: the eight accents
// of the KibaOS palette, in palette order. The card in the window shows them.
const accents = [
  "#2f6bea", // Royal blue
  "#4d6fe8", // Periwinkle
  "#7a8bf0", // Lilac
  "#2bb8b0", // Teal
  "#29b6d8", // Aqua
  "#39a9dc", // Sky
  "#2a93d4", // Azure
  "#0f7bc4", // Deep blue
];

const accentRow = document.querySelector(".card__accents");
for (const color of accents) {
  const dot = document.createElement("span");
  dot.style.background = color;
  accentRow.append(dot);
}
