#include "mic_session.h"

namespace gtx {

void MicSession::startTest() {
    mode = MicMode::Test;
    // A test that starts from a test-paused feed leaves a plain pause behind:
    // if it fails, the button must not claim a resume it never offered.
    if (pause == FeedPause::ByTest) pause = FeedPause::ByUser;
}

void MicSession::stopTest() {
    mode = MicMode::Idle;
    pause = FeedPause::ByTest; // the button now offers "Resume live feed"
}

void MicSession::stopFeed() {
    mode = MicMode::Idle;
    pause = FeedPause::ByUser; // the button now offers "Test microphone"
}

void MicSession::resumeFeed() {
    // Clears the pause only: the mode is left alone on purpose. A meter-only
    // capture may still own the device, and the tick has to see it as ours so
    // it can close it and arm the feed (clearing the mode here left the capture
    // open with nothing claiming it, and the feed never started).
    pause = FeedPause::None;
}

void MicSession::feedArmed() {
    mode = MicMode::Live;
    pause = FeedPause::None;
}

void MicSession::startMeter() {
    mode = MicMode::MeterOnly;
}

void MicSession::stopMeter() {
    mode = MicMode::Idle;
}

void MicSession::failCapture() {
    // A reopen that fails must not tear the session down: the retry loop keys
    // off "capture should be running", so the mode survives.
    if (recovering) return;
    mode = MicMode::Idle;
    // The pause (if any) stays: a feed paused before the test stays paused.
}

void MicSession::clearCapture() {
    mode = MicMode::Idle;
    // The pause survives, but its origin does not: with no test to resume, the
    // button goes back to "Test microphone".
    if (pause == FeedPause::ByTest) pause = FeedPause::ByUser;
}

void MicSession::pauseForDriverWork() {
    if (pause == FeedPause::None) pause = FeedPause::ByUser;
}

void MicSession::selectSpeaker() {
    pause = FeedPause::None;
}

void MicSession::muteClearedOn(const std::wstring& dev) {
    if (dev.empty()) return;
    muteCleared = true;
    muteClearedDev = dev;
}

bool MicSession::takeClearedMute(std::wstring& dev) {
    if (!muteCleared) return false;
    muteCleared = false;
    dev = muteClearedDev;
    muteClearedDev.clear();
    return true;
}

// The feed control. It never says "Test microphone": a click on it stops or
// resumes the virtual mic, and a stopped feed leaves "Resume live feed" behind
// so the way back is one click, not a test nobody asked for.
const wchar_t* micButtonLabel(const MicSession& s, bool micOn, bool cablePresent) {
    if (s.testing()) return L"Live feed off"; // disabled while a test owns the mic
    if (s.cableLive()) return L"Stop live feed";
    if (micOn && cablePresent)
        return s.feedPaused() ? L"Resume live feed" : L"Stop live feed";
    return L"Live feed off"; // no capture endpoint or the mic is switched off
}

bool micButtonEnabled(const MicSession& s, bool micOn, bool cablePresent) {
    // Nothing to stop, resume or arm without a microphone and the CABLE
    // endpoint; a running test owns the capture, so the feed waits for it.
    return micOn && cablePresent && !s.testing();
}

// The test control: separate on purpose, because a test opens the microphone,
// can play the processed voice through the speakers and may clear a Windows
// mute - all things that have to be chosen, not inherited from a feed click.
const wchar_t* micTestLabel(const MicSession& s) {
    return s.testing() ? L"Stop test" : L"Test microphone";
}

bool micTestEnabled(const MicSession& s, bool micOn) {
    // The live feed already owns the capture; testing on top of it would mean
    // stopping the feed as a side effect of a test click.
    return micOn && !s.cableLive();
}

} // namespace gtx
