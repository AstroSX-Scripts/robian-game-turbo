package rgt.embed;

/** The native engine. {@link #started} is false when it could not be loaded; the game then runs without it. */
final class Engine {
    static final String TAG = "NullGameTurbo";
    static final int DOWN = 0, MOVE = 1, UP = 2;
    static boolean started;

    private Engine() {}

    /** Reads the profile and hooks the graphics calls. Call before the game draws. */
    static native boolean start(String profile, int width, int height, float refreshRate);

    /** x and y in window widths, time on the uptime clock; pointer -1 lifts all. */
    static native void touched(int action, int pointer, float x, float y, long timeNs);

    /** {x, y}: from window pixels to the size the game draws at. */
    static native void touchScale(float[] out);
}
