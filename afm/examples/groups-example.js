// Generic example logic with send groups for the BlueV8 simulation engine (sim.api 1).
// Synthetic only: every ID is made up. Replay test: groups-example.test.json (see afm/API.md,
// "发送组", "手动开关 Engage" and "离线测试"). The replay runs as a new install does: the declared
// groups are on (none turned off in the menu) and Engage is up, so "Idle" is on and "Cylinders",
// which waits for Engage, is off.
var sendGroups = ["Idle", "Cylinders"];
var engageGroups = ["Cylinders"];

function onFrame(frame) {}

function onTick(ms) {
    if (ms % 10 !== 0) return;
    if (sim.groupActive("Idle")) sim.output(0x300, [1]);
    if (sim.groupActive("Cylinders")) sim.output(0x301, [2]);
}

function onStop() { sim.note("engaged " + sim.engaged()); }
