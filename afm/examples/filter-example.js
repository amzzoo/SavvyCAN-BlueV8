// onFrameFilter example (issue #4): synthetic, no vehicle content. onFrame gets only 8-byte
// standard frames 0x100..0x10F and any 0x7E8 frame; every other frame is received and counted
// as filtered, and still moves the logic clock, so onTick runs as without a filter.
var onFrameFilter = {
    mode: "INCLUDE",
    rules: [
        {id: "0x100-0x10F", type: 11, dlc: 8},
        {id: "0x7E8"}
    ]
};

var seen = 0, ticks = 0;

function onFrame(frame) {
    seen++;
    sim.output(0x200, [frame.id & 0xFF, frame.data.length]);
}

function onTick(ms) {
    ticks++;
}

function onStop() {
    sim.note("seen " + seen + " ticks " + ticks);
}
