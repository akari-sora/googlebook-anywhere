package dev.iml1s.googlebook.rehostboot;

/** ro.rh.mouse=1: what of the tablet's mouse goes to the guest, and when. A press and a release go at once; moves and turns of the
 *  wheel are joined, so that a frame brings at most one of each. A press always gets its release: from the mouse, or from end().
 *  Pure decisions, the caller owns the frames and the sending: while wantsFrame() says so, call frame() with the next one. */
final class MouseJoin {
    // MotionEvent's numbers
    static final int DOWN = 0, UP = 1, MOVE = 2, CANCEL = 3, HOVER_MOVE = 7, SCROLL = 8, HOVER_ENTER = 9, HOVER_EXIT = 10,
            BUTTON_PRESS = 11, BUTTON_RELEASE = 12;
    private static final int PRIMARY = 1, NONE = -1;

    /** False: it did not go, because the guest is not there or the place is not in its picture. */
    interface Out {
        boolean send(long timeMs, int action, int buttons, int button, int meta, float x, float y, float v, float h);
    }

    private final Out out;
    private boolean pressed;            // the guest has a press without its end
    private int held;                   // and these buttons, each to be released
    private boolean hovering;
    private boolean touch;              // a touch is under way
    int kept;                           // so many events of the mouse came in it and stayed here
    private float lastX, lastY;         // where the guest has the pointer
    private boolean moved, turned;      // in this frame
    private int waiting = NONE, waitingButtons;
    private long waitingTime, wheelTime;
    private float waitingX, waitingY, wheelX, wheelY, wheelV, wheelH;
    private boolean wheel;
    private int wheelButtons, meta;

    MouseJoin(Out out) { this.out = out; }

    void event(long time, int action, int buttons, int button, int meta, float x, float y, float v, float h) {
        if (touch) {
            kept++;
            return;
        }
        this.meta = meta;
        if (pressed && (action == DOWN || action == HOVER_ENTER || action == HOVER_MOVE)) end(time, false);   // its end was not told
        switch (action) {
            case HOVER_ENTER:
            case HOVER_MOVE:
                move(time, HOVER_MOVE, buttons, x, y);
                if (!moved) flush(false);
                break;
            case HOVER_EXIT:            // a press comes right behind it, or the pointer has left the window
                if (hovering || waiting != NONE) move(time, HOVER_EXIT, buttons, x, y);
                break;
            case MOVE:
                if (!pressed) break;
                move(time, MOVE, buttons != 0 ? buttons : PRIMARY, x, y);
                if (!moved) flush(false);
                break;
            case SCROLL:
                if (!wheel) wheelV = wheelH = 0;
                wheel = true;
                wheelV += v;
                wheelH += h;
                wheelTime = time;
                wheelButtons = buttons;
                wheelX = x;
                wheelY = y;
                if (!turned) flush(false);
                break;
            case DOWN:
                if (waiting == HOVER_EXIT) waiting = NONE;
                flush(true);
                pressed = send(time, DOWN, buttons != 0 ? buttons : PRIMARY, 0, x, y, 0, 0);
                if (pressed) hovering = false;
                break;
            case BUTTON_PRESS:
                if (!pressed || (held & button) != 0) break;
                flush(true);
                if (send(time, BUTTON_PRESS, buttons, button, x, y, 0, 0)) held |= button;
                break;
            case BUTTON_RELEASE:
                if ((held & button) == 0) break;
                flush(true);
                held &= ~button;
                send(time, BUTTON_RELEASE, buttons, button, x, y, 0, 0);
                break;
            case UP:
                if (!pressed) break;
                flush(true);
                letGo(time, x, y);
                pressed = false;
                send(time, UP, 0, 0, x, y, 0, 0);
                break;
            case CANCEL:
                end(time, false);
                break;
            default:
                break;
        }
    }

    boolean pressed() { return pressed; }

    /** A touch begins, or the last one has ended. The guest takes all that is injected for one device and refuses the mouse in a touch:
     *  so the mouse leaves before it, and nothing of it goes until it is over. The touch goes over a way of its own: a move right at its
     *  end came before that end (seen), so moves and the wheel wait for the next frame. A press does not. */
    void touch(long time, boolean under) {
        if (under && !touch) {
            end(time, true);
            kept = 0;
        }
        if (!under && touch) moved = turned = true;
        touch = under;
    }

    boolean wantsFrame() { return moved || turned || waiting != NONE || wheel; }

    void frame() {
        moved = turned = false;
        flush(true);
    }

    /** The window lost the focus, or is left altogether: the press is taken back, as Android does it. No release of its buttons:
     *  Chrome clicks at a button's release, whatever comes behind it. */
    void end(long time, boolean left) {
        if (pressed) {
            waiting = NONE;
            pressed = false;
            held = 0;
            send(time, CANCEL, 0, 0, lastX, lastY, 0, 0);
        }
        if (!left) return;
        waiting = NONE;
        wheel = false;
        exit(time);
    }

    private void letGo(long time, float x, float y) {
        while (held != 0) {
            int button = Integer.lowestOneBit(held);
            held &= ~button;
            send(time, BUTTON_RELEASE, held, button, x, y, 0, 0);
        }
    }

    private void exit(long time) {
        if (hovering) send(time, HOVER_EXIT, 0, 0, lastX, lastY, 0, 0);
        hovering = false;
    }

    private void move(long time, int action, int buttons, float x, float y) {
        waiting = action;
        waitingTime = time;
        waitingButtons = buttons;
        waitingX = x;
        waitingY = y;
    }

    /** Sends what waits, the move before the wheel. Without `all` only what this frame has not had yet. */
    private void flush(boolean all) {
        if (waiting != NONE && (all || !moved)) {
            int action = waiting;
            waiting = NONE;
            moved = true;
            if (action == HOVER_EXIT) exit(waitingTime);
            else if (send(waitingTime, action, waitingButtons, 0, waitingX, waitingY, 0, 0)) hovering = action == HOVER_MOVE;
            else if (action == HOVER_MOVE) exit(waitingTime);      // beside the guest's picture
        }
        if (wheel && (all || !turned)) {
            wheel = false;
            turned = true;
            send(wheelTime, SCROLL, wheelButtons, 0, wheelX, wheelY, wheelV, wheelH);
        }
    }

    private boolean send(long time, int action, int buttons, int button, float x, float y, float v, float h) {
        if (!out.send(time, action, buttons, button, meta, x, y, v, h)) return false;
        lastX = x;
        lastY = y;
        return true;
    }
}
