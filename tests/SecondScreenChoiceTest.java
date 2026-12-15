// The display the second screen's panel goes on (android/java SecondScreenChoice). Run by ctest (second_screen_choice)
// where there is a JDK: java -cp <classes> io.github.acnhrecomp.SecondScreenChoiceTest
package io.github.acnhrecomp;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

public class SecondScreenChoiceTest {
    private static int failed;

    private static void check(int got, int want, String what) {
        if (got == want) return;
        failed++;
        System.err.println("FAILED: " + what + ": got " + got + ", want " + want);
    }

    private static SecondScreenChoice.Candidate d(int id, int flags, int state, boolean presentation) {
        return new SecondScreenChoice.Candidate(id, flags, state, presentation, true);
    }

    private static final int ON = 2, OFF = SecondScreenChoice.STATE_OFF;
    private static final int PRES = SecondScreenChoice.FLAG_PRESENTATION, PRIV = SecondScreenChoice.FLAG_PRIVATE;

    public static void main(String[] args) {
        Set<Integer> none = new HashSet<>();
        // A phone alone: no second screen.
        check(SecondScreenChoice.pick(Arrays.asList(d(0, 0, ON, false)), 0, none), -1, "one display");
        check(SecondScreenChoice.pick(new ArrayList<SecondScreenChoice.Candidate>(), 0, none), -1, "no list");
        // A dual-screen handheld: the other built-in screen, made for presentations.
        List<SecondScreenChoice.Candidate> thor = Arrays.asList(d(0, 0, ON, false), d(2, PRES, ON, true));
        check(SecondScreenChoice.pick(thor, 0, none), 2, "the other screen");
        // The game moved to the other screen: the panel goes on the first.
        check(SecondScreenChoice.pick(thor, 2, none), 0, "never the game's own");
        // Off (a lid closed, the lower screen turned off), or gone.
        check(SecondScreenChoice.pick(Arrays.asList(d(0, 0, ON, false), d(2, PRES, OFF, true)), 0, none), -1, "off");
        check(SecondScreenChoice.pick(Arrays.asList(d(0, 0, ON, false),
                new SecondScreenChoice.Candidate(2, PRES, ON, true, false)), 0, none), -1, "no longer valid");
        // Another app's own display (a screen recorder's virtual display) is never used.
        check(SecondScreenChoice.pick(Arrays.asList(d(0, 0, ON, false), d(5, PRIV, ON, false)), 0, none), -1, "private");
        check(SecondScreenChoice.pick(Arrays.asList(d(0, 0, ON, false), d(5, PRIV | PRES, ON, true)), 0, none), -1,
              "private, even for presentations");
        // A presentation display before another one, whatever their ids.
        check(SecondScreenChoice.pick(Arrays.asList(d(0, 0, ON, false), d(3, 0, ON, false), d(7, 0, ON, true)), 0, none),
              7, "the category first");
        check(SecondScreenChoice.pick(Arrays.asList(d(0, 0, ON, false), d(3, 0, ON, false), d(7, PRES, ON, false)), 0, none),
              7, "the flag counts as the category");
        // Without one, any other public display; the lowest id among equals.
        check(SecondScreenChoice.pick(Arrays.asList(d(0, 0, ON, false), d(4, 0, ON, false), d(3, 0, ON, false)), 0, none),
              3, "the lowest id");
        check(SecondScreenChoice.pick(Arrays.asList(d(0, 0, ON, false), d(9, PRES, ON, true), d(8, PRES, ON, true)), 0, none),
              8, "the lowest id among presentation displays");
        // One where the panel could not be shown is passed over, until it goes away (SecondScreen.java).
        Set<Integer> bad = new HashSet<>(Arrays.asList(2));
        check(SecondScreenChoice.pick(Arrays.asList(d(0, 0, ON, false), d(2, PRES, ON, true), d(4, 0, ON, false)), 0, bad),
              4, "a failed one passed over");
        check(SecondScreenChoice.pick(thor, 0, bad), -1, "only a failed one");
        check(SecondScreenChoice.pick(thor, 0, null), 2, "no failed set");
        if (failed > 0) System.exit(1);
        System.out.println("second_screen_choice: ok");
    }
}
