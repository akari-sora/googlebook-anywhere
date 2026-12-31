package dev.iml1s.rehost;

import android.os.IBinder;
import android.os.ServiceManager;
import android.os.SystemClock;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;
import java.io.File;
import java.io.FileDescriptor;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/** NewUsers with Android's user service, once in a start (tune ro.rh.no_new_users=1, default off). */
final class NewUsersStart {
    private static final String TAG = "RhNewUsers";
    private static final Path NOTE = Path.of("/data/rh/no_new_users");

    /** Off and without a note, as in every start so far: one look for the file, no thread, no question to Android. */
    static void start() {
        String asked = EmulatedStorage.property("ro.rh.no_new_users"), removal = EmulatedStorage.property("ro.rh.gk_remove");
        Boolean on = NewUsers.job(asked, removal, Files.exists(NOTE, LinkOption.NOFOLLOW_LINKS));
        if ("1".equals(asked) && !Boolean.TRUE.equals(on)) Log.w(TAG, "ro.rh.gk_remove is on: ro.rh.no_new_users counts as off");
        if (on == null) return;
        Thread t = new Thread(() -> {
            // From the second start on Android has the restrictions from its own file, before anybody sees a page. The first one sets them here.
            while (!"1".equals(EmulatedStorage.property("sys.boot_completed"))) SystemClock.sleep(100);
            String said = NewUsers.run(on, NOTE, p -> EmulatedStorage.owner(p.toString()), new Service());
            Log.println(said.startsWith("RED") ? Log.ERROR : Log.INFO, TAG, said);
        }, TAG);
        t.setDaemon(true);
        t.start();
    }

    /** By name: Android changes these calls from release to release. */
    private static final class Service implements NewUsers.Users {
        private Object users;

        private Object call(String name, Object... args) throws Exception {
            if (users == null) {
                IBinder b = ServiceManager.checkService("user");
                if (b == null) throw new IllegalStateException("no user service");
                users = Class.forName("android.os.IUserManager$Stub").getMethod("asInterface", IBinder.class).invoke(null, b);
            }
            for (Method m : Class.forName("android.os.IUserManager").getMethods()) {
                if (!m.getName().equals(name) || args.length != 0 && m.getParameterCount() != args.length) continue;
                Object[] with = args;
                if (args.length == 0) Arrays.fill(with = new Object[m.getParameterCount()], true);     // getUsers: every "exclude" it has
                try {
                    return m.invoke(users, with);
                } catch (InvocationTargetException e) {
                    throw new IllegalStateException(String.valueOf(e.getCause()));
                }
            }
            throw new NoSuchMethodException(name);
        }

        @Override public Map<Integer, Boolean> there() throws Exception {
            Map<Integer, Boolean> out = new TreeMap<>();
            for (Object u : (List<?>) call("getUsers")) out.put(u.getClass().getField("id").getInt(u), (Boolean) u.getClass().getMethod("isFull").invoke(u));
            return out;
        }

        @Override public boolean has(int user, String key) throws Exception {
            return (boolean) call("hasBaseUserRestriction", key, user);
        }

        @Override public void set(int user, String key, boolean on) throws Exception {
            call("setUserRestriction", key, on, user);
        }

        /** Android saves about two seconds later. The file's time changes when it begins to write, so there is a little more to wait then. */
        @Override public boolean saved(int user) {
            File f = new File("/data/system/users/" + user + ".xml");
            long was = f.lastModified();
            for (int i = 0; i < 60; i++) {
                SystemClock.sleep(1000);
                if (f.lastModified() == was) continue;
                SystemClock.sleep(5000);
                return true;
            }
            return false;
        }

        @Override public void force(Path folder) throws Exception {
            FileDescriptor d = Os.open(folder.toString(), OsConstants.O_RDONLY, 0);
            try {
                Os.fsync(d);
            } finally {
                Os.close(d);
            }
        }
    }

    private NewUsersStart() {}
}
