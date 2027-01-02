package com.wiicompiled.spm;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Config.toml, the one place every setting is kept: the game's Options menu writes it while playing,
 * and the start screen's settings write it here before a start. Only the lines asked about are
 * touched; everything else (comments, tables the app doesn't know) stays as it was. No Android here
 * (ConfigTomlTest).
 */
final class ConfigToml {
    private final File file;
    private final List<String> lines;
    private boolean changed;

    ConfigToml(File file) throws IOException {
        this.file = file;
        lines = file.isFile()
                ? new ArrayList<>(Arrays.asList(new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8).split("\r?\n")))
                : new ArrayList<>();
    }

    /** The value as written ("true", "1.50", "'/path'"), or null. */
    String get(String table, String key) {
        final int at = find(table, key);
        if (at < 0) return null;
        final String line = lines.get(at);
        return bare(line.substring(line.indexOf('=') + 1));
    }

    int getInt(String table, String key, int otherwise) {
        try {
            return Integer.parseInt(String.valueOf(get(table, key)));
        } catch (NumberFormatException e) {
            return otherwise;
        }
    }

    float getFloat(String table, String key, float otherwise) {
        try {
            return Float.parseFloat(String.valueOf(get(table, key)));
        } catch (NumberFormatException e) {
            return otherwise;
        }
    }

    boolean getBoolean(String table, String key, boolean otherwise) {
        final String v = get(table, key);
        return "true".equals(v) || (!"false".equals(v) && otherwise);
    }

    void set(String table, String key, String value) {
        final int at = find(table, key);
        final String line = key + " = " + value;
        if (at >= 0) {
            if (value.equals(get(table, key))) return;
            lines.set(at, line);
        } else {
            int head = -1;
            for (int i = 0; i < lines.size() && head < 0; ++i) if (table.equals(tableAt(i))) head = i;
            if (head < 0) {
                if (!lines.isEmpty() && !lines.get(lines.size() - 1).isEmpty()) lines.add("");
                lines.add("[" + table + "]");
                head = lines.size() - 1;
            }
            lines.add(head + 1, line);
        }
        changed = true;
    }

    /** Sets a value the player has not got yet. */
    void ensure(String table, String key, String value) {
        if (get(table, key) == null) set(table, key, value);
    }

    /** Writes the file if anything changed: whole or not at all. */
    void save() throws IOException {
        if (!changed) return;
        final File next = new File(file.getPath() + ".new");
        Files.write(next.toPath(), (String.join("\n", lines) + "\n").getBytes(StandardCharsets.UTF_8));
        Files.move(next.toPath(), file.toPath(), StandardCopyOption.REPLACE_EXISTING);
        changed = false;
    }

    private String tableAt(int i) {
        final String line = bare(lines.get(i));
        return line.startsWith("[") && line.endsWith("]") ? line.substring(1, line.length() - 1).trim() : null;
    }

    private int find(String table, String key) {
        String in = "";
        for (int i = 0; i < lines.size(); ++i) {
            final String head = tableAt(i);
            if (head != null) {
                in = head;
                continue;
            }
            final int eq = lines.get(i).indexOf('=');
            if (eq > 0 && in.equals(table) && lines.get(i).substring(0, eq).trim().equals(key)) return i;
        }
        return -1;
    }

    /** Without its comment and the space round it (a # inside quotes is no comment). */
    private static String bare(String s) {
        char quote = 0;
        for (int i = 0; i < s.length(); ++i) {
            final char c = s.charAt(i);
            if (quote != 0) {
                if (c == quote) quote = 0;
            } else if (c == '"' || c == '\'') {
                quote = c;
            } else if (c == '#') {
                return s.substring(0, i).trim();
            }
        }
        return s.trim();
    }
}
