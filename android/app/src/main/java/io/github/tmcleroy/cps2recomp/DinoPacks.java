// SPDX-License-Identifier: GPL-3.0-only
package io.github.tmcleroy.cps2recomp;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.util.HashMap;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

// Only the file names and checksums in the APK are accepted, never paths supplied by a document.
final class DinoPacks {
    static synchronized void install(File home, InputStream archive, InputStream manifest) throws Exception {
        Map<String, String> expected = new HashMap<>();
        BufferedReader lines = new BufferedReader(new InputStreamReader(manifest, StandardCharsets.US_ASCII));
        for (String line; (line = lines.readLine()) != null;) {
            String[] fields = line.split("  ", 2);
            if (fields.length != 2 || !fields[1].matches("assets/(fighters/)?[a-z0-9_]+[.]pack")
                    || expected.put(fields[1], fields[0]) != null) throw new IOException("Invalid catalog");
        }
        if (!expected.containsKey("assets/dd_select.pack") || archive == null) throw new IOException("No pack");
        File active = new File(home, "dino-dd");
        File previous = new File(home, "dino-dd.old");
        if (!active.exists() && previous.exists()) Files.move(previous.toPath(), active.toPath());
        File stage = Files.createTempDirectory(home.toPath(), "dino-import-").toFile();
        try {
            byte[] buffer = new byte[65536];
            int remaining = 192 * 1024 * 1024;
            try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(archive))) {
                for (ZipEntry entry; (entry = zip.getNextEntry()) != null;) {
                    String name = entry.getName();
                    String digest = expected.remove(name);
                    if (digest == null || entry.isDirectory()) throw new IOException("Unexpected entry");
                    File target = new File(stage, name);
                    Files.createDirectories(target.getParentFile().toPath());
                    MessageDigest sha = MessageDigest.getInstance("SHA-256");
                    try (OutputStream out = new FileOutputStream(target)) {
                        for (int n; (n = zip.read(buffer)) != -1;) {
                            if ((remaining -= n) < 0) throw new IOException("Archive too large");
                            sha.update(buffer, 0, n);
                            out.write(buffer, 0, n);
                        }
                    }
                    if (!String.format("%064x", new java.math.BigInteger(1, sha.digest())).equals(digest))
                        throw new IOException("Wrong pack version");
                }
            }
            if (!expected.isEmpty()) throw new IOException("Incomplete archive");
            discard(previous);
            if (active.exists()) Files.move(active.toPath(), previous.toPath());
            try {
                Files.move(stage.toPath(), active.toPath());
            } catch (IOException e) {
                if (previous.exists()) Files.move(previous.toPath(), active.toPath());
                throw e;
            }
            discard(previous);
        } finally {
            discard(stage);
        }
    }

    private static void discard(File tree) {
        File[] files = tree.listFiles();
        if (files != null) for (File child : files) discard(child);
        tree.delete();
    }
}
