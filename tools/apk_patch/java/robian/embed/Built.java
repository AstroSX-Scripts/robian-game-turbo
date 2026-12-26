package robian.embed;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;

/**
 * What the patcher found in this game and packed into it. A file and not constants: the same
 * classes then go into every game, and the app can patch without a compiler.
 */
final class Built {
    private static final String FILE = "assets/robian/built";

    /** The full name of the game's own component factory, or empty. */
    final String factory;

    /** Names the packed menu; another one has another name. */
    final String menu;

    private Built(String factory, String menu) {
        this.factory = factory;
        this.menu = menu;
    }

    // Through the class loader: the component factory is asked for before there is a Context.
    static Built read(ClassLoader loader) throws IOException {
        try (InputStream input = loader.getResourceAsStream(FILE)) {
            if (input == null) throw new IOException(FILE + " is missing");
            BufferedReader lines =
                    new BufferedReader(new InputStreamReader(input, StandardCharsets.UTF_8));
            String factory = lines.readLine(), menu = lines.readLine();
            if (menu == null || menu.isEmpty()) throw new IOException(FILE + " is damaged");
            return new Built(factory, menu);
        }
    }
}
