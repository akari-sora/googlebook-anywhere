package dev.iml1s.googlebook.rehostboot;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.attribute.PosixFilePermissions;

/** The tablet's battery for the guest (switch ro.rh.battery): one line, "rh1 LEVEL STATUS PLUGGED\n", renamed into a folder of the
 *  guest that its health part watches (guest/hal/health/rhbattery.h, which also says what the guest makes of it). Written
 *  only when one of the three differs: Android's battery message comes with every change of the voltage too. Programs in the
 *  guest can change that folder, and this process writes with the app's own rights: it follows no link there, and what it
 *  writes is made outside the guest. */
final class GuestBattery {
    private final Path dir, state, fresh;
    private String last;

    GuestBattery(File files) {
        dir = new File(files, "guestroot/data/rh/battery").toPath();
        state = dir.resolve("state");
        fresh = new File(files, "battery.new").toPath();
    }

    /** Before a guest starts, with the switch off too: what an earlier start said is gone. With the switch on the folder is
     *  there before the guest's health part looks for it, whatever Android's first message says. */
    void begin(boolean on) throws IOException {
        last = null;
        if (Files.isDirectory(dir, LinkOption.NOFOLLOW_LINKS)) Files.deleteIfExists(state);
        if (on) folder();
    }

    private void folder() throws IOException {
        if (Files.isDirectory(dir, LinkOption.NOFOLLOW_LINKS)) return;
        Files.deleteIfExists(dir);
        Files.createDirectories(dir.getParent());
        Files.createDirectory(dir);
        Files.setPosixFilePermissions(dir, PosixFilePermissions.fromString("rwxr-xr-x"));
    }

    /** The four extras of ACTION_BATTERY_CHANGED. Returns the line if the guest is told something new, else null. */
    String put(int level, int scale, int status, int plugged) throws IOException {
        if (level < 0 || scale <= 0 || level > scale) return null;      // the message has no level: the guest keeps what it has
        String line = "rh1 " + (int) (level * 100L / scale) + " " + (status >= 1 && status <= 5 ? status : 1) + " "
                + (plugged != 0 ? 1 : 0) + "\n";
        if (line.equals(last)) return null;
        // The guest's health part is another user of the guest: open to read, whatever this process hides by default.
        Files.write(fresh, line.getBytes(StandardCharsets.US_ASCII));
        Files.setPosixFilePermissions(fresh, PosixFilePermissions.fromString("rw-r--r--"));
        folder();
        Files.move(fresh, state, StandardCopyOption.ATOMIC_MOVE);       // a link called "state" is replaced, not followed
        last = line;
        return line;
    }
}
