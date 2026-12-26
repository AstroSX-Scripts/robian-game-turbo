package robian.embed;

/**
 * The native engine. {@link #started} is false when it could not be loaded; the game then runs
 * without it.
 */
final class Engine {
    static final String TAG = "RobianGameTurbo";
    static boolean started;

    private Engine() {}

    /** Reads the profile and hooks the graphics calls. Call before the game draws. */
    static native boolean start(String profile, int width, int height, float refreshRate);

    /** {x, y}: from window pixels to the size the game draws at. */
    static native void touchScale(float[] out);

    /** The low latency setting as it is now. */
    static native boolean lowLatency();
}
