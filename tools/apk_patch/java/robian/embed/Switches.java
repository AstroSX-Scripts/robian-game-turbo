package robian.embed;

import android.content.Context;

import java.io.File;

/**
 * The parts of the engine the in-game menu can turn off or on, read when the game starts, each by a
 * file of its name in files/robian. The menu stays, so a part can be changed again.
 */
final class Switches {
    static final String ENGINE = "off_engine";
    static final String TOUCHES = "off_touches";
    static final String GAME_LOG = "on_game_log";

    private Switches() {}

    static boolean set(Context context, String name) {
        return new File(new File(context.getFilesDir(), "robian"), name).exists();
    }
}
