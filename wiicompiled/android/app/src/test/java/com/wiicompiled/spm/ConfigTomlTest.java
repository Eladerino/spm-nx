package com.wiicompiled.spm;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/** Config.toml from the app's side: what it doesn't touch stays as it was. */
public final class ConfigTomlTest {
    private static int checks, failed;

    private static void check(boolean ok, String what) {
        ++checks;
        if (!ok) {
            ++failed;
            System.out.println("FAIL " + what);
        }
    }

    public static void main(String[] args) throws Exception {
        final File file = File.createTempFile("Config", ".toml");
        try {
            final String kept = "# mine\n[video]\nshow_fps = true # a note\naspect_mode = 1\n\n[gamepad]\njump = \"a\"\n\n"
                    + "[paths]\ndvd_root = '/old #1/game'\n";
            Files.write(file.toPath(), kept.getBytes(StandardCharsets.UTF_8));
            ConfigToml c = new ConfigToml(file);
            check(c.getBoolean("video", "show_fps", false), "a value before a comment");
            check(c.getInt("video", "aspect_mode", 2) == 1, "a number");
            check("'/old #1/game'".equals(c.get("paths", "dvd_root")), "a # in quotes is no comment");
            check(c.get("touch", "size") == null && c.getInt("touch", "size", 1) == 1, "a missing value");
            check(c.get("gamepad", "aspect_mode") == null, "a key of another table");
            c.save();
            check(read(file).equals(kept), "unchanged when nothing is set");

            c.ensure("video", "aspect_mode", "2");
            c.set("paths", "dvd_root", "'/new/game'");
            c.set("touch", "size", "3");
            c.set("touch", "swap_sides", "1");
            c.save();
            c = new ConfigToml(file);
            check(c.getInt("video", "aspect_mode", 0) == 1, "ensure leaves the player's");
            check("'/new/game'".equals(c.get("paths", "dvd_root")), "a value replaced");
            check(c.getInt("touch", "size", 0) == 3 && c.getInt("touch", "swap_sides", 0) == 1, "a new table");
            check(read(file).startsWith(kept.replace("/old #1/game", "/new/game")), "the rest is as it was");
            check(read(file).split("\\[touch\\]", -1).length == 2, "one [touch]");

            Files.write(file.toPath(), new byte[0]);
            c = new ConfigToml(file);
            c.set("video", "gpu_compat", "0");
            c.save();
            check(new ConfigToml(file).getInt("video", "gpu_compat", 9) == 0, "an empty file");
        } finally {
            check(file.delete() && !new File(file.getPath() + ".new").exists(), "nothing left behind");
        }
        System.out.println("config_toml: " + checks + " checks, " + failed + " failed");
        System.exit(failed == 0 ? 0 : 1);
    }

    private static String read(File file) throws Exception {
        return new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8);
    }
}
