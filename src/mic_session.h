// The microphone session: one explicit state instead of a handful of booleans
// spread across the mic button, the UI timer, the source dropdowns and the tray.
//
// Every recent mic regression came from two of those flags disagreeing (a test
// "running" while the capture was gone, a paused feed with nothing offering to
// resume it). The whole session now lives in this struct, the transitions are
// named, and tests/mic_session.cpp drives them headlessly - no window, no audio
// device, no CABLE.
//
// State:
//   mode   what the microphone is doing (Idle / MeterOnly / Live / Test)
//   pause  why the CABLE feed is held off (None / ByUser / ByTest)
//   plus the transient reopen guard and the Windows-mute latch the stop paths
//   need, because they are part of the same lifecycle.
#pragma once

#include <string>

namespace gtx {

// What the microphone is doing right now.
enum class MicMode {
    Idle,       // not capturing
    MeterOnly,  // capturing only to drive the level meter (feeds nothing)
    Live,       // virtual-mic feed armed: CABLE Output is the processed mic
    Test,       // manual test: capture + talkback + meter
};

// Why the CABLE feed is held off. Both origins now read "Resume live feed" on
// the feed button: a test is started from its own control, never as the default
// action of the one that stops the feed. (The origin is still kept because the
// stop paths differ - a test pause is the one a test can clear again.)
enum class FeedPause {
    None,
    ByUser,  // stopped with "Stop live feed"
    ByTest,  // ended with "Stop test"
};

struct MicSession {
    MicMode mode = MicMode::Idle;
    FeedPause pause = FeedPause::None;
    // Inside an automatic reopen: a failed reopen is not a stop, and the mute
    // the session cleared must not be put back between the two attempts.
    bool recovering = false;
    bool keepClearedMute = false; // reopening: hand the cleared mute to the next session
    // Status suffix for the Windows mute this session cleared and put back. It
    // is appended to the message that ends the session (error or not), then
    // spent, so no later message inherits it.
    std::wstring muteNote;
    // The mute this session cleared on the endpoint, so stopping can put it back.
    bool muteCleared = false;
    std::wstring muteClearedDev;

    bool testing() const { return mode == MicMode::Test; }
    bool cableLive() const { return mode == MicMode::Live; }
    bool meterOnly() const { return mode == MicMode::MeterOnly; }
    bool feedPaused() const { return pause != FeedPause::None; }
    bool pausedByTest() const { return pause == FeedPause::ByTest; }
    // A capture that must be running right now (meter-only included: it is a
    // capture, it just feeds nothing).
    bool captureWanted() const { return mode != MicMode::Idle; }

    // ---- transitions (each one mirrors exactly what the caller used to do) ----
    void startTest();      // Test microphone
    void stopTest();       // Stop test: capture ends, feed paused by the test
    void stopFeed();       // Stop live feed: capture ends, feed paused by the user
    void resumeFeed();     // Resume live feed: pause cleared, the tick re-arms
    void feedArmed();      // the tick armed the CABLE feed
    void startMeter();     // level metering only (no test, no feed)
    void stopMeter();
    void failCapture();    // capture died or refused to open (not a "stop")
    void clearCapture();   // mic disabled / source changed: drop it, forget a test pause
    void pauseForDriverWork(); // hold the feed off without touching an active mode
    void selectSpeaker();  // speaker output re-selected: pause cleared

    // ---- Windows mute bookkeeping ----
    void muteClearedOn(const std::wstring& dev);
    bool takeClearedMute(std::wstring& dev); // true once, then the latch is empty
};

// Two controls, two jobs. The feed button stops and resumes the virtual mic and
// never starts a test; the test button is the only thing that does. `micOn` and
// `cablePresent` keep "Resume live feed" off the screen when there is nothing to
// resume, and disable the feed control when the feed cannot run.
const wchar_t* micButtonLabel(const MicSession& s, bool micOn, bool cablePresent);
bool micButtonEnabled(const MicSession& s, bool micOn, bool cablePresent);
const wchar_t* micTestLabel(const MicSession& s);
bool micTestEnabled(const MicSession& s, bool micOn);

} // namespace gtx
