// Tests of fast/vr/vr_dialogue.h's DialogueChange: g++ -std=c++20 -I../include vr_dialogue_change_tests.cpp && ./a.out
#include "fast/vr/vr_dialogue.h"

#include <cstdio>

using Fast::Vr::DialogueChange;
using Fast::Vr::DialoguePage;
using Fast::Vr::DialoguePlacer;
using Fast::Vr::DialogueSpeaker;

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) {
        ++failures;
        std::printf("FAILED: %s\n", what);
    }
}
constexpr float kFrame = 1.0F / 72.0F;

DialoguePage Page(uint32_t number, float x, float y, float width, float height) {
    DialoguePage page;
    page.Shown = true, page.Number = number;
    const float bubble[4] = {x, y, width, height}, image[4] = {x - 1.0F, y - 1.0F, width + 2.0F, height + 10.0F};
    for (int axis = 0; axis < 4; ++axis) page.Bubble[axis] = bubble[axis], page.Image[axis] = image[axis];
    return page;
}
DialoguePage Turning(DialoguePage page, bool closing = false) {
    page.Turning = true, page.Closing = closing;
    return page;
}
DialoguePage Opening() {
    DialoguePage page;
    page.Opening = true;
    return page;
}

// Some frames of the same page; the smallest share of the bubble, and the largest steps of its size and its share
struct Seen {
    float Least = 1.0F, Step = 0.0F, Grow = 0.0F, MostWords = 0.0F;
};
Seen Run(DialogueChange& change, const DialoguePage& page, float seconds, bool elsewhere = false) {
    Seen seen;
    for (float at = 0.0F; at < seconds; at += kFrame) {
        const float share = change.Background(), width = change.Size(0);
        const bool was = change.Shown();
        change.Update(page, elsewhere, kFrame);
        seen.Least = std::min(seen.Least, change.Background());
        seen.Step = std::max(seen.Step, std::fabs(change.Background() - share));
        if (was && change.Shown()) seen.Grow = std::max(seen.Grow, std::fabs(change.Size(0) - width));
        seen.MostWords = std::max(seen.MostWords, change.Words(page));
    }
    return seen;
}
bool Covers(const DialogueChange& change, const DialoguePage& page) {
    float kept[4];
    return change.Kept(kept) && kept[0] <= page.Image[0] && kept[1] <= page.Image[1] &&
           kept[0] + kept[2] >= page.Image[0] + page.Image[2] - 0.01F && kept[1] + kept[3] >= page.Image[1] + page.Image[3] - 0.01F;
}
} // namespace

int main() {
    const auto first = Page(1, 40.0F, 165.0F, 247.0F, 60.0F), second = Page(2, 150.0F, 181.0F, 102.0F, 28.0F);
    {   // It comes up at the first page's size, never at a stroke
        DialogueChange change;
        Run(change, {}, 0.1F);
        Check(!change.Shown(), "nothing said, nothing shown");
        Run(change, Opening(), 0.3F);
        Check(!change.Shown(), "a window opening shows no bubble yet");
        change.Update(first, false, kFrame);
        Check(change.Starts() && change.Background() < 0.1F && change.Words(first) == 0.0F, "it comes up softly");
        Check(change.Size(0) == 247.0F && change.Size(1) == 60.0F, "at the page's size");
        Check(Covers(change, first), "its words are kept off the panel at once");
        const auto seen = Run(change, first, 0.4F);
        Check(!change.Starts() && change.Background() == 1.0F && change.Words(first) == 1.0F && seen.Step < 0.25F, "and is there");
    }
    {   // A page turned: the bubble stays, no step in its size, no words in the wrong place
        DialogueChange change;
        Run(change, first, 0.5F);
        auto seen = Run(change, Turning(first), 0.1F);
        Check(seen.Least == 1.0F && change.Words(first) == 0.0F && change.Size(0) == 247.0F, "turning: the words go, the bubble stays");
        change.Update(second, false, kFrame);
        Check(change.Words(second) == 0.0F && Covers(change, first) && Covers(change, second), "the new page: both places kept off the panel");
        seen = Run(change, second, 0.4F);
        Check(seen.Least == 1.0F && seen.Grow < 20.0F, "its size goes over evenly");
        Check(change.Size(0) == 102.0F && change.Size(1) == 28.0F && change.Words(second) == 1.0F, "to the new page's");
        float kept[4];
        Check(change.Kept(kept) && kept[2] == second.Image[2], "only its own place kept then");
    }
    {   // The window closed and opened again for the next text: the bubble never leaves
        DialogueChange change;
        Run(change, first, 0.5F);
        float least = Run(change, Turning(first, true), 0.05F).Least;
        least = std::min(least, Run(change, {}, 0.05F).Least);
        Check(Covers(change, first), "the words' place stays kept off the panel after them");
        least = std::min(least, Run(change, Opening(), 0.37F).Least);
        Check(change.Words(Opening()) == 0.0F, "no words while it opens");
        const auto seen = Run(change, second, 0.4F);
        Check(std::min(least, seen.Least) == 1.0F && seen.Grow < 20.0F && change.Size(0) == 102.0F, "one text to the next without a gap");
    }
    {   // Slower: a window that opens only as the bubble has begun to go
        DialogueChange change;
        Run(change, first, 0.5F);
        auto seen = Run(change, {}, 0.2F);
        Check(change.Shown() && seen.Least < 1.0F, "nothing follows: it begins to go");
        seen = Run(change, Opening(), 0.3F);
        Check(change.Background() == 1.0F && seen.Step < 0.25F, "it comes back softly");
        // ... and one that opens for ever
        Run(change, Opening(), 2.5F);
        Check(!change.Shown(), "not for ever");
    }
    {   // The end of a talk
        DialogueChange change;
        Run(change, first, 0.5F);
        Run(change, Turning(first, true), 0.05F);
        const auto seen = Run(change, {}, 0.4F);
        float kept[4];
        Check(!change.Shown() && seen.Step < 0.25F && !change.Kept(kept), "it leaves softly");
        change.Update(Turning(first), false, kFrame);
        Check(!change.Shown(), "what is left of a page brings no bubble");
    }
    {   // Somebody else speaks: it leaves where it stands and comes up in the other place
        DialogueChange change;
        Run(change, first, 0.5F);
        int frames = 0;
        do {
            change.Update(second, true, kFrame);
            Check(change.Words(second) == 0.0F && (!change.Shown() || (change.Size(0) == 247.0F && change.Leaving())), "it does not change as it leaves");
            Check(Covers(change, first) && Covers(change, second), "neither page on the panel, up to the last frame");
        } while (change.Shown() && ++frames < 100);
        Check(frames > 5 && frames < 20, "in a moment");
        change.Update(second, true, kFrame);
        Check(change.Starts() && change.Size(0) == 102.0F, "then up in its new place");
        Run(change, second, 0.4F);
        Check(change.Background() == 1.0F && change.Words(second) == 1.0F, "and there");
    }
    {   // A sign's boards stay while its page is turned
        auto sign = first, next = second;
        sign.Wood = next.Wood = true;
        DialogueChange change;
        Run(change, sign, 0.5F);
        Run(change, Turning(sign), 0.1F);
        Check(change.Words(Turning(sign)) == 1.0F, "a sign's boards while a page is turned");
        change.Update(next, false, kFrame);
        Check(change.Words(next) == 1.0F, "and with the next one");
        change.Update({}, false, kFrame);
        Check(change.Boards(), "and no bubble in their place after them");
    }
    {   // Where the bubble is: the same speaker's next text is no other place
        DialoguePlacer placer;
        DialogueSpeaker speaker;
        speaker.Talk = 1, speaker.Known = true, speaker.Face[2] = -2.0F;
        const float eye[3] = {}, head[4] = {0.0F, 0.0F, 0.0F, 1.0F}, half[2] = {0.3F, 0.07F};
        Check(!placer.Elsewhere(speaker, false), "nowhere yet");
        placer.Update(speaker, eye, head, half, false, kFrame);
        speaker.Face[0] = 0.1F;
        Check(!placer.Elsewhere(speaker, false), "a nod is no other place");
        Check(placer.Elsewhere(speaker, true), "the other side of the speaker is");
        auto other = speaker;
        other.Talk = 2;
        Check(placer.Elsewhere(other, false), "another talk is");
        other = speaker, other.Face[0] = 1.5F;
        Check(placer.Elsewhere(other, false), "somebody far from there is");
        other = speaker, other.Known = false;
        Check(placer.Elsewhere(other, false), "nobody to stand by is");
    }
    std::printf(failures == 0 ? "all passed\n" : "%d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
