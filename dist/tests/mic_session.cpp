// Headless test for the microphone session state machine (src/mic_session.cpp).
// No window, no audio device, no CABLE: it drives the transitions the button,
// the timer, the dropdowns and the tray use, and checks every derived value the
// app branches on plus the button label they produce.
#include "../src/mic_session.h"

#include <cstdio>
#include <string>

using gtx::FeedPause;
using gtx::MicMode;
using gtx::MicSession;

static int g_failed = 0;
static int g_checks = 0;

static void check(bool ok, const char* what) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::printf("FAIL: %s\n", what);
}

static void label(const MicSession& s, const wchar_t* want, const char* what,
                  bool micOn = true, bool cable = true) {
    std::wstring got = gtx::micButtonLabel(s, micOn, cable);
    if (got != want) {
        ++g_failed;
        std::printf("FAIL: %s (label '%ls', want '%ls')\n", what, got.c_str(), want);
    }
    ++g_checks;
}

static void labelTest(const MicSession& s, const wchar_t* want, const char* what) {
    std::wstring got = gtx::micTestLabel(s);
    if (got != want) {
        ++g_failed;
        std::printf("FAIL: %s (test label '%ls', want '%ls')\n", what, got.c_str(), want);
    }
    ++g_checks;
}

int main() {
    // ---- idle ----
    {
        MicSession s;
        check(s.mode == MicMode::Idle, "fresh session is idle");
        check(!s.captureWanted(), "idle wants no capture");
        check(!s.feedPaused(), "idle feed is not paused");
        label(s, L"Stop live feed", "idle label is the feed control");
        labelTest(s, L"Test microphone", "idle test control");
    }

    // ---- manual test, then Stop test -> resume ----
    {
        MicSession s;
        s.startTest();
        check(s.testing() && s.captureWanted(), "startTest -> Test");
        check(!s.feedPaused(), "a test from idle is not paused");
        label(s, L"Live feed off", "feed control is inert during a test");
        labelTest(s, L"Stop test", "running test label");

        s.stopTest();
        check(s.mode == MicMode::Idle && !s.captureWanted(), "Stop test ends the capture");
        check(s.pausedByTest(), "Stop test pauses the feed by the test");
        check(!s.testing(), "Stop test clears testing");
        label(s, L"Resume live feed", "paused-by-test label");

        // Resume clears the pause; the tick then arms the feed.
        s.resumeFeed();
        check(!s.feedPaused(), "resume clears the pause");
        check(s.mode == MicMode::Idle, "resume from idle stays idle");
        label(s, L"Stop live feed", "resumed, not yet armed");
        s.feedArmed();
        check(s.cableLive() && !s.feedPaused(), "feedArmed -> Live, pause cleared");
        check(s.captureWanted(), "live feed wants a capture");
        label(s, L"Stop live feed", "live feed label");
    }

    // ---- explicit feed stop keeps the test reachable ----
    {
        MicSession s;
        s.feedArmed();
        s.stopFeed();
        check(s.mode == MicMode::Idle, "Stop live feed ends the capture");
        check(s.pause == FeedPause::ByUser, "Stop live feed pauses by the user");
        // A stopped feed leaves the way back, not a test nobody asked for.
        label(s, L"Resume live feed", "paused-by-user label is resume");

        // A test from a user pause; a failure returns to that pause, not to idle.
        s.startTest();
        check(s.testing(), "test starts from a user pause");
        check(s.pause == FeedPause::ByUser, "test keeps the user pause behind it");
        s.failCapture();
        check(s.mode == MicMode::Idle, "failed test returns to idle");
        check(s.pause == FeedPause::ByUser, "failed test keeps the user pause");
        label(s, L"Resume live feed", "failed test leaves the resume offer");
    }

    // ---- a test started from a test pause forgets that pause ----
    {
        MicSession s;
        s.startTest();
        s.stopTest();          // -> paused by test
        s.startTest();         // impossible from the button, but defined here
        check(s.testing(), "test from a test pause");
        check(s.pause == FeedPause::ByUser, "test demotes a test pause to a user pause");
        s.failCapture();
        label(s, L"Resume live feed", "no test taken from a demoted test pause");
    }

    // ---- meter-only ----
    {
        MicSession s;
        s.startMeter();
        check(s.meterOnly() && s.captureWanted(), "startMeter -> MeterOnly");
        check(!s.testing() && !s.cableLive(), "meter is not a test and not the feed");
        label(s, L"Stop live feed", "metering label");
        s.stopMeter();
        check(s.mode == MicMode::Idle, "stopMeter -> Idle");

        // Metering over a paused feed returns the session to that pause.
        s.stopTest();
        s.startMeter();
        check(s.meterOnly(), "meter over a test pause");
        s.stopMeter();
        check(s.pausedByTest(), "meter stop restores the test pause");
        label(s, L"Resume live feed", "meter stop keeps the resume offer");

        // The feed preempts the meter.
        s.startMeter();
        s.feedArmed();
        check(s.cableLive() && !s.meterOnly(), "feed armed replaces the meter");
    }

    // ---- resume while the meter owns the capture ----
    {
        MicSession s;
        s.stopTest();      // -> paused by the test
        s.startMeter();    // the meter opened the device while paused
        check(s.meterOnly() && s.pausedByTest(), "metering over a paused feed");
        s.resumeFeed();
        check(!s.feedPaused(), "resume clears the pause with the meter running");
        check(s.meterOnly(), "resume keeps the meter's capture claimed");
        check(s.captureWanted(), "the open capture is still ours to close");
        label(s, L"Stop live feed", "resume label is gone once resumed");
        s.feedArmed(); // what the tick does after closing the meter capture
        check(s.cableLive() && !s.meterOnly(), "feed armed after the meter");
        label(s, L"Stop live feed", "resumed feed label");
    }

    // ---- reopen guard ----
    {
        MicSession s;
        s.startTest();
        s.recovering = true;
        s.failCapture();
        check(s.testing(), "a failed reopen keeps the session");
        s.recovering = false;
        s.failCapture();
        check(s.mode == MicMode::Idle, "the last failure ends the session");
    }

    // ---- mic disabled / source changed ----
    {
        MicSession s;
        s.startTest();
        s.stopTest();
        s.clearCapture();
        check(s.mode == MicMode::Idle, "clearCapture -> Idle");
        check(s.pause == FeedPause::ByUser, "clearCapture forgets the test pause");
        label(s, L"Resume live feed", "source change keeps the resume offer");

        MicSession t;
        t.feedArmed();
        t.clearCapture();
        check(!t.cableLive(), "clearCapture drops the live feed");
    }

    // ---- driver work and speaker re-selection ----
    {
        MicSession s;
        s.feedArmed();
        s.pauseForDriverWork();
        check(s.cableLive(), "driver work leaves an active feed alone");
        check(s.pause == FeedPause::ByUser, "driver work holds the feed off");
        s.selectSpeaker();
        check(!s.feedPaused(), "re-selecting the speaker output clears the pause");

        MicSession t;
        t.stopTest();
        t.pauseForDriverWork();
        check(t.pause == FeedPause::ByTest, "driver work keeps a test pause as it was");
    }

    // ---- label guards ----
    {
        MicSession s;
        s.stopTest();
        label(s, L"Resume live feed", "resume label needs a mic", true, true);
        label(s, L"Live feed off", "no resume label with the mic off", false, true);
        label(s, L"Live feed off", "no resume label without CABLE", true, false);
    }

    // ---- two controls: the feed button never starts a test ----
    {
        MicSession s;
        check(gtx::micButtonEnabled(s, true, true), "feed control needs mic + CABLE");
        check(!gtx::micButtonEnabled(s, false, true), "feed control off with the mic off");
        check(!gtx::micButtonEnabled(s, true, false), "feed control off without CABLE");
        check(gtx::micTestEnabled(s, true), "test control available at rest");
        check(!gtx::micTestEnabled(s, false), "test control off with the mic off");

        s.feedArmed();
        check(!gtx::micTestEnabled(s, true), "a running feed owns the capture: no test");
        s.stopFeed();
        check(gtx::micTestEnabled(s, true), "the test control frees up once the feed stops");
        label(s, L"Resume live feed", "a stopped feed leaves a resume");
        labelTest(s, L"Test microphone", "and a test only from its own control");

        s.startTest();
        check(!gtx::micButtonEnabled(s, true, true), "the feed control waits for the test");
        label(s, L"Live feed off", "feed control while a test runs");
        labelTest(s, L"Stop test", "test control while a test runs");
        s.stopTest();
        label(s, L"Resume live feed", "after Stop test the feed control resumes");
        check(gtx::micTestEnabled(s, true), "and the test control is available again");
    }

    // ---- Windows mute latch ----
    {
        MicSession s;
        check(!s.muteCleared, "no mute latched at start");
        s.muteClearedOn(L"Microphone (ME6S)");
        check(s.muteCleared, "mute latched");
        std::wstring dev;
        check(s.takeClearedMute(dev), "mute taken once");
        check(dev == L"Microphone (ME6S)", "mute names the endpoint");
        check(!s.muteCleared && s.muteClearedDev.empty(), "latch is empty after taking");
        check(!s.takeClearedMute(dev), "second take is empty");
        s.muteClearedOn(L""); // an unnamed endpoint is never latched
        check(!s.muteCleared, "empty endpoint is not latched");
    }

    // ---- end-of-test note ----
    {
        MicSession s;
        check(s.muteNote.empty(), "no note at start");
        s.muteNote = L"muted Microphone (ME6S) again";
        check(!s.muteNote.empty(), "note armed");
        s.muteNote.clear();
        check(s.muteNote.empty(), "note spent");
    }

    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
