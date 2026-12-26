package robian.embed;

import android.content.Context;

import java.io.File;

/**
 * The parts of the engine the in-game menu can turn off, read when the game starts: a file of each
 * name in files/robian turns its part off. The menu stays, so a part can be turned on again.
 */
final class Switches {
    static final String ENGINE = "off_engine";
    static final String TOUCHES = "off_touches";
    static final String LOGS = "off_logs";

    private Switches() {}

    static boolean off(Context context, String name) {
        return new File(new File(context.getFilesDir(), "robian"), name).exists();
    }
}
