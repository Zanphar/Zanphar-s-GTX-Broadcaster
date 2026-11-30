// Checks the face detector's post-processing: overlapping anchor hits collapse
// to one box per face, and the box chosen for framing is the largest central
// face rather than simply the highest detector score.
#include "gtx/ai_vision.h"
#include <cstdio>
#include <vector>

using C = gtx::AiVision::FaceCand;

static int fails = 0;
static void check(bool cond, const char* what) {
    printf("%s  %s\n", cond ? "PASS" : "FAIL", what);
    if (!cond) ++fails;
}

int main() {
    // 1. Five anchors on one face: suppression keeps exactly one box, the
    //    strongest of the cluster.
    {
        std::vector<C> c;
        for (int i = 0; i < 5; ++i)
            c.push_back({0.50f + i * 0.004f, 0.45f, 0.22f + i * 0.002f, 0.28f, 0.9f - i * 0.05f});
        C out;
        bool ok = gtx::AiVision::pickFace(c, nullptr, out);
        check(ok && c.size() == 1, "five overlapping anchors collapse to one face");
        check(ok && out.w < 0.225f, "the survivor is the strongest anchor");
    }

    // 2. Big central face against a smaller background face that scores higher.
    {
        std::vector<C> c = { {0.50f, 0.45f, 0.26f, 0.33f, 0.72f},
                             {0.90f, 0.30f, 0.10f, 0.13f, 0.95f} };
        C out;
        check(gtx::AiVision::pickFace(c, nullptr, out) && out.cx == 0.50f,
              "largest central face wins over a higher-scoring background face");
    }

    // 3. Same pair with the scores swapped: still the central one.
    {
        std::vector<C> c = { {0.50f, 0.45f, 0.26f, 0.33f, 0.95f},
                             {0.90f, 0.30f, 0.10f, 0.13f, 0.65f} };
        C out;
        check(gtx::AiVision::pickFace(c, nullptr, out) && out.cx == 0.50f,
              "score order does not change the choice");
    }

    // 4. Two same-size faces either side of the middle: the central one is
    //    chosen on every run, so the frame cannot alternate between them.
    {
        int first = -1;
        bool stable = true;
        for (int i = 0; i < 200; ++i) {
            std::vector<C> c = { {0.32f, 0.5f, 0.20f, 0.25f, 0.80f},
                                 {0.60f, 0.5f, 0.20f, 0.25f, 0.80f + (i % 7) * 0.01f} };
            C out;
            gtx::AiVision::pickFace(c, nullptr, out);
            int pick = out.cx > 0.5f ? 1 : 0;
            if (first < 0) first = pick;
            else if (pick != first) stable = false;
        }
        check(stable && first == 1, "equal-size faces: the central one is chosen every run");
    }

    // 5. Stickiness: while the tracked face is still detected, a slightly larger
    //    neighbour must not steal the frame; with no history the neighbour wins.
    {
        C prev{0.45f, 0.50f, 0.20f, 0.25f, 1.f};
        std::vector<C> c = { {0.45f, 0.50f, 0.20f, 0.25f, 0.85f},
                             {0.56f, 0.50f, 0.22f, 0.275f, 0.90f} };
        C out;
        gtx::AiVision::pickFace(c, &prev, out);
        check(out.cx == 0.45f, "tracking keeps the current face over a slightly bigger neighbour");
        std::vector<C> c2 = c;
        C out2;
        gtx::AiVision::pickFace(c2, nullptr, out2);
        check(out2.cx == 0.56f, "without history the bigger neighbour is taken");
    }

    // 6. Nothing above the confidence floor.
    {
        std::vector<C> none;
        C out;
        check(!gtx::AiVision::pickFace(none, nullptr, out), "no candidates reports false");
    }

    if (fails) printf("FACE PICK: FAIL (%d)\n", fails);
    else printf("FACE PICK: OK\n");
    return fails ? 1 : 0;
}
