package robian.embed;

/**
 * The native engine. {@link #started} is false when it could not be loaded; the game then runs
 * without it.
 */
final class Engine {
    static final String TAG = "RobianGameTurbo";
    static boolean started;

    private Engine() {}

    /**
     * Prepares Java hooks and gives {@code screenHooks} its natives; false when ART cannot be
     * hooked.
     */
    static native boolean hookJava(Class<?> screenHooks);

    /**
     * Reads the profile and hooks the graphics calls. Call before the game draws. {@code
     * javaLayer}: the screen's Java layer (ScreenHooks) is installed.
     */
    static native boolean start(
            String profile, int width, int height, float refreshRate, boolean javaLayer);
}
