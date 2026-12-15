// Which display the second screen's panel goes on (SecondScreen.java). Nothing of Android is used, so a JDK can test it
// (tests/SecondScreenChoiceTest.java, ctest second_screen_choice).
package io.github.acnhrecomp;

import java.util.List;
import java.util.Set;

final class SecondScreenChoice {
    // android.view.Display's values
    static final int FLAG_PRIVATE = 4, FLAG_PRESENTATION = 8;
    static final int STATE_OFF = 1;

    // A display as DisplayManager lists it: `presentation` when it is in DISPLAY_CATEGORY_PRESENTATION
    static final class Candidate {
        final int id, flags, state;
        final boolean presentation, valid;

        Candidate(int id, int flags, int state, boolean presentation, boolean valid) {
            this.id = id;
            this.flags = flags;
            this.state = state;
            this.presentation = presentation;
            this.valid = valid;
        }
    }

    private SecondScreenChoice() {}

    // The display for the panel, or -1 for none. Never the game's own (`own`), one that is gone or off, another app's
    // own (a private display: a recording or a virtual screen), nor one where showing failed before (`failed`). One
    // made for presentations (a dual-screen handheld's other screen, a monitor or TV) comes first, then any other;
    // among those the lowest id, so the choice stays the same while nothing changes.
    static int pick(List<Candidate> displays, int own, Set<Integer> failed) {
        int best = -1;
        boolean bestPresentation = false;
        for (Candidate d : displays) {
            if (d.id == own || !d.valid || d.state == STATE_OFF || (d.flags & FLAG_PRIVATE) != 0) continue;
            if (failed != null && failed.contains(d.id)) continue;
            boolean presentation = d.presentation || (d.flags & FLAG_PRESENTATION) != 0;
            if (best < 0 || (presentation && !bestPresentation) || (presentation == bestPresentation && d.id < best)) {
                best = d.id;
                bestPresentation = presentation;
            }
        }
        return best;
    }
}
