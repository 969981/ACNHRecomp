// The second screen (Settings > Controls > Second screen, input.second_screen; off by default): on a dual-screen
// handheld (AYN Thor and the like) or another display connected to the phone, a panel of big buttons for the game's
// shortcuts: Pockets (X), Map (+), NookPhone (ZL), Reactions (ZR) and the settings screen. A button pressed there is
// the game's button pressed (platform_android_second_screen.cpp, through nativeButton), so nothing of the game is read
// or changed. platform_android.cpp calls show() while the setting is on and the game is in front, hide() otherwise,
// on the UI thread.
//
// The panel is a Presentation, a window on the other display that belongs to the game's activity. It never takes the
// focus (FLAG_NOT_FOCUSABLE): a window that has it gets the controller's buttons and the keyboard, and the game would
// lose them. Touches on it still reach it. Displays coming, going, turning off and on move it (DisplayListener).
package io.github.acnhrecomp;

import android.app.Activity;
import android.app.Presentation;
import android.content.Context;
import android.content.DialogInterface;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Display;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

public final class SecondScreen {
    // A button of the panel: its index in platform_android_second_screen.cpp's kButtons, down or up.
    private static native void nativeButton(int id, boolean down);
    private static native void nativeLog(String what);

    // The panel's buttons, in kButtons' order
    private static final int POCKETS = 0, MAP = 1, PHONE = 2, REACTIONS = 3, SETTINGS = 4;

    private static Activity activity;
    private static DisplayManager displays;
    private static DisplayManager.DisplayListener listener;
    private static Panel panel;
    private static final Set<Integer> failed = new HashSet<>();  // displays it could not be shown on, until they go

    private SecondScreen() {}

    public static void show(Activity a) {
        if (activity != a) hide();
        activity = a;
        if (displays == null) displays = (DisplayManager) a.getSystemService(Context.DISPLAY_SERVICE);
        if (displays == null) {
            nativeLog("no display service");
            return;
        }
        if (listener == null) {
            listener = new DisplayManager.DisplayListener() {
                @Override
                public void onDisplayAdded(int id) {
                    update();
                }

                @Override
                public void onDisplayRemoved(int id) {
                    failed.remove(id);
                    update();
                }

                @Override
                public void onDisplayChanged(int id) {
                    update();
                }
            };
            displays.registerDisplayListener(listener, new Handler(Looper.getMainLooper()));
        }
        update();
    }

    public static void hide() {
        if (displays != null && listener != null) displays.unregisterDisplayListener(listener);
        listener = null;
        dismiss("put away");
        activity = null;
    }

    private static void dismiss(String why) {
        Panel p = panel;
        panel = null;
        if (p == null) return;
        try {
            p.dismiss();
        } catch (RuntimeException e) {  // its display already gone
        }
        nativeButton(-1, false);  // nothing stays held
        nativeLog(why);
    }

    // The game's display: the activity's own (Android 11+), else the default one, where it always is before 11.
    private static int ownDisplay(Activity a) {
        Display d = null;
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                d = a.getDisplay();
            } catch (RuntimeException e) {
            }
        }
        if (d == null) d = a.getWindowManager().getDefaultDisplay();
        return d != null ? d.getDisplayId() : Display.DEFAULT_DISPLAY;
    }

    private static void update() {
        if (activity == null || displays == null) return;
        if (activity.isFinishing() || activity.isDestroyed()) {
            hide();
            return;
        }
        Set<Integer> presentation = new HashSet<>();
        for (Display d : displays.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION)) presentation.add(d.getDisplayId());
        List<SecondScreenChoice.Candidate> list = new ArrayList<>();
        for (Display d : displays.getDisplays())
            list.add(new SecondScreenChoice.Candidate(d.getDisplayId(), d.getFlags(), d.getState(),
                    presentation.contains(d.getDisplayId()), d.isValid()));
        int id = SecondScreenChoice.pick(list, ownDisplay(activity), failed);
        if (panel != null && panel.isShowing() && panel.getDisplay().getDisplayId() == id) return;
        dismiss(id < 0 ? "no second display" : "moved to display " + id);
        if (id < 0) return;
        Display d = displays.getDisplay(id);
        if (d == null) return;
        Panel p = new Panel(activity, d);
        try {
            p.show();
        } catch (RuntimeException e) {  // WindowManager.InvalidDisplayException, BadTokenException: not one for it
            failed.add(id);
            nativeLog("display " + id + " (" + d.getName() + ") refused the panel: " + e);
            update();
            return;
        }
        panel = p;
        nativeLog("shown on display " + id + " (" + d.getName() + ", flags " + d.getFlags() + ")");
    }

    private static final class Panel extends Presentation {
        Panel(Context outer, Display display) {
            super(outer, display);
        }

        @Override
        protected void onCreate(Bundle saved) {
            super.onCreate(saved);
            Window w = getWindow();
            if (w != null)
                w.addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            setCancelable(false);  // Back on that screen does not close it
            setOnDismissListener(new DialogInterface.OnDismissListener() {
                @Override
                public void onDismiss(DialogInterface dialog) {
                    if (panel == Panel.this) {  // dismissed by Android: its display went away
                        panel = null;
                        nativeButton(-1, false);
                    }
                }
            });
            setContentView(content(getContext()));
        }
    }

    // Two rows of big buttons on the island's sky. The context is the other display's (its density).
    private static View content(Context c) {
        LinearLayout root = new LinearLayout(c);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER);
        int pad = Screen.dp(c, 12);
        root.setPadding(pad, pad, pad, pad);
        root.setBackground(new GradientDrawable(GradientDrawable.Orientation.TL_BR,
                new int[] {Color.rgb(160, 222, 200), Color.rgb(196, 230, 160)}));
        LinearLayout top = row(c), bottom = row(c);
        top.addView(key(c, POCKETS, Screen.t("Pockets", "Bolsos"), "X", Screen.GREEN));
        top.addView(key(c, MAP, Screen.t("Map", "Mapa"), "+", Screen.BLUE));
        top.addView(key(c, PHONE, "NookPhone", "ZL", Screen.ORANGE));
        bottom.addView(key(c, REACTIONS, Screen.t("Reactions", "Reações"), "ZR", Screen.RED));
        bottom.addView(key(c, SETTINGS, Screen.t("Settings", "Configurações"), "", Screen.BROWN));
        root.addView(top);
        root.addView(bottom);
        return root;
    }

    private static LinearLayout row(Context c) {
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setLayoutParams(new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));
        return r;
    }

    // A button: down while a finger is on it (the game sees it held), with the pad button it is under its name.
    private static View key(Context c, final int id, String name, String button, int color) {
        final TextView v = new TextView(c);
        v.setText(button.isEmpty() ? name : name + "\n" + button);
        v.setGravity(Gravity.CENTER);
        v.setTextSize(20);
        v.setTypeface(Typeface.DEFAULT_BOLD);
        v.setTextColor(Color.WHITE);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(color);
        bg.setCornerRadius(Screen.dp(c, 22));
        v.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1f);
        int m = Screen.dp(c, 6);
        lp.setMargins(m, m, m, m);
        v.setLayoutParams(lp);
        v.setOnTouchListener(new View.OnTouchListener() {
            @Override
            public boolean onTouch(View view, MotionEvent e) {
                switch (e.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        nativeButton(id, true);
                        view.setAlpha(0.6f);
                        view.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                        return true;
                    case MotionEvent.ACTION_UP:
                    case MotionEvent.ACTION_CANCEL:
                        nativeButton(id, false);
                        view.setAlpha(1f);
                        return true;
                    default:
                        return true;
                }
            }
        });
        return v;
    }
}
