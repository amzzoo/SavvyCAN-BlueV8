// Generic example logic for the BlueV8 simulation engine (sim.api 1). Synthetic only:
// it watches one 16-bit value and reports when the value stays above a threshold.
// Nothing here is vehicle- or manufacturer-specific; every ID and limit is made up.
// Replay test: threshold-example.test.json (see afm/API.md).

var CONFIG = {
    inputId: 0x100,   // frame carrying the value
    valueByte: 0,     // big-endian 16-bit value in data[valueByte], data[valueByte + 1]
    threshold: 3000,  // ACTIVE once the value stays above this ...
    holdMs: 100,      // ... for this long
    hysteresis: 200,  // back to IDLE below threshold - hysteresis
    timeoutMs: 500,   // no input frame for this long: the value is stale, not used
    outputId: 0x200   // status frame: [1 ACTIVE / 0 IDLE, value high byte, value low byte];
                      // [0, 0xFF, 0xFF]: back to IDLE because the input went stale
};

// Decision, separate from the engine: a pure function of (previous state, value, time).
function decide(previous, value, nowMs, cfg) {
    var next = { active: previous.active, aboveSince: previous.aboveSince };
    if (value > cfg.threshold) {
        if (next.aboveSince < 0) next.aboveSince = nowMs;
        if (!next.active && nowMs - next.aboveSince >= cfg.holdMs) next.active = true;
    } else {
        next.aboveSince = -1;
        if (next.active && value < cfg.threshold - cfg.hysteresis) next.active = false;
    }
    return next;
}

// Engine binding: state lives in these variables for one Start..Stop run.
var state = { active: false, aboveSince: -1 };
var lastValue = -1, lastInputMs = -1, stale = false;

function update(nowMs) {
    if (lastValue < 0 || stale) return; // no valid current value: no decision
    var next = decide(state, lastValue, nowMs, CONFIG);
    if (next.active !== state.active)
        sim.output(CONFIG.outputId, [next.active ? 1 : 0, (lastValue >> 8) & 0xFF, lastValue & 0xFF]);
    state = next;
}

function onFrame(frame) {
    // Too short to hold the value: not a valid input (the value goes stale if nothing better comes).
    if (frame.id !== CONFIG.inputId || frame.data.length < CONFIG.valueByte + 2) return;
    lastValue = (frame.data[CONFIG.valueByte] << 8) | frame.data[CONFIG.valueByte + 1];
    lastInputMs = frame.t / 1000;
    stale = false;
    update(lastInputMs);
}

function onTick(nowMs) {
    if (lastInputMs >= 0 && !stale && nowMs - lastInputMs > CONFIG.timeoutMs) {
        // The last value is too old to act on: report it, fall back to IDLE, restart the hold.
        stale = true;
        sim.flagInsufficient("input 0x" + CONFIG.inputId.toString(16) + " missing for more than " + CONFIG.timeoutMs + " ms");
        if (state.active) sim.output(CONFIG.outputId, [0, 0xFF, 0xFF]);
        state = { active: false, aboveSince: -1 };
    }
    update(nowMs);
}

function onStop() {
    sim.note("final state " + (state.active ? "ACTIVE" : "IDLE") + ", last value " + lastValue + (stale ? " (stale)" : ""));
}
