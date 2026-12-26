// SPDX-License-Identifier: GPL-3.0-only
package io.github.tmcleroy.cps2recomp;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Locale;

// Private Android builds only. No network or shared storage access.
final class DinoBundle {
    interface Source { InputStream open(String name) throws IOException; }

    static String sha256(File file) throws Exception {
        MessageDigest hash = MessageDigest.getInstance("SHA-256");
        try (InputStream in = new BufferedInputStream(new FileInputStream(file))) {
            byte[] buf = new byte[65536];
            for (int n; (n = in.read(buf)) != -1;) hash.update(buf, 0, n);
        }
        return String.format(Locale.ROOT, "%064x", new java.math.BigInteger(1, hash.digest()));
    }

    static synchronized File prepare(File home, Source assets) throws Exception {
        File rom = new File(home, "dino.zip");
        String digest;
        try (BufferedReader in = new BufferedReader(new InputStreamReader(
                assets.open("private/dino.sha256"), StandardCharsets.US_ASCII))) {
            digest = in.readLine();
        }
        if (!rom.isFile() || !sha256(rom).equals(digest)) {
            File tmp = new File(home, "dino.zip.part");
            try {
                try (InputStream in = assets.open("private/dino.zip"); OutputStream out = new FileOutputStream(tmp)) {
                    byte[] buf = new byte[65536];
                    for (int n; (n = in.read(buf)) != -1;) out.write(buf, 0, n);
                }
                if (!sha256(tmp).equals(digest)) throw new IOException("Game data mismatch");
                Files.move(tmp.toPath(), rom.toPath(), StandardCopyOption.REPLACE_EXISTING);
            } finally {
                tmp.delete();
            }
        }
        // Verify cached files on the worker thread. A missing or damaged pack is repaired locally.
        File root = new File(home, "dino-dd");
        boolean valid = root.isDirectory();
        if (valid) {
            try (BufferedReader lines = new BufferedReader(new InputStreamReader(
                    assets.open("dino-dd.sha256"), StandardCharsets.US_ASCII))) {
                for (String line; (line = lines.readLine()) != null;) {
                    String[] parts = line.split("  ", 2);
                    File file = new File(root, parts[1]);
                    if (!file.isFile() || !sha256(file).equals(parts[0])) {
                        valid = false;
                        break;
                    }
                }
            }
        }
        if (!valid) {
            try (InputStream zip = assets.open("private/Dino-DD.zip");
                 InputStream manifest = assets.open("dino-dd.sha256")) {
                DinoPacks.install(home, zip, manifest);
            }
        }
        return rom;
    }

    static String roomCode(String entered) {
        String code = entered.trim().replace("-", "").replace(" ", "").toUpperCase(Locale.ROOT);
        if (!code.matches("[23456789ABCDEFGHJKMNPQRSTUVWXYZ]{6}")) return "";
        return code.substring(0, 3) + "-" + code.substring(3);
    }

    static String[] arguments(File rom, File game, boolean roster, int hostSize, String join) {
        String features = (roster ? "jimmy_dd" : "-jimmy_dd") + ",free_play,skip_intro";
        if (hostSize != 0) {
            if ((hostSize != 2 && hostSize != 3) || !join.isEmpty()) throw new IllegalArgumentException();
            features += ",online_match_players=" + (hostSize - 2);
        }
        ArrayList<String> args = new ArrayList<>(Arrays.asList("--rom", rom.getPath(),
            "--eeprom", new File(game, "saves/eeprom.bin").getPath(),
            "--settings", new File(game, "settings.ini").getPath(), "--features", features));
        if (hostSize != 0) args.add("--host");
        if (!join.isEmpty()) {
            String code = roomCode(join);
            if (code.isEmpty()) throw new IllegalArgumentException();
            args.add("--join");
            args.add(code);
        }
        return args.toArray(new String[0]);
    }
}
