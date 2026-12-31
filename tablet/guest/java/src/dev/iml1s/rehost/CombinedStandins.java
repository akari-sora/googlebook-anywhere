package dev.iml1s.rehost;

import android.os.Binder;
import android.os.ServiceManager;
import java.util.Arrays;

/**
 * Consolidates ApexStub and all NullService binder endpoints into one guest
 * ART process so boundary stand-ins occupy a single declared host service slot.
 * Leading flags: --no-apex (skip apexservice), --netagent (run RhNetAgent on a thread), --one (guest.sh
 * ro.rh.standins_one=1: the touch, key and IME helpers run here too, as threads; see MotionInjector.startThreads).
 */
public final class CombinedStandins {
    public static void main(String[] args) throws Exception {
        boolean withApex = true;
        boolean netAgent = false;
        boolean one = false;
        int start = 0;
        while (start < args.length && args[start].startsWith("--")) {
            if ("--no-apex".equals(args[start])) {
                withApex = false;
            } else if ("--netagent".equals(args[start])) {
                netAgent = true;
            } else if ("--one".equals(args[start])) {
                one = true;
            } else {
                System.err.println("rhstandins: unknown flag " + args[start]);
            }
            start++;
        }
        if (withApex) {
            ApexStub apex = new ApexStub();
            ServiceManager.addService("apexservice", apex);
            System.err.println("rhstandins: apexservice registered");
        }
        NullService.registerAll(Arrays.copyOfRange(args, start, args.length));
        System.err.println("rhstandins: all standins registered, entering binder pool");
        if (netAgent && RhNetAgent.enabled()) {
            RhNetAgent.start();
            System.err.println("rhstandins: network agent thread started");
        }
        if (one) MotionInjector.startThreads();
        if (DeskLinks.enabled()) DeskLinks.start();
        if (WorkWatch.enabled()) WorkWatch.start();
        NewUsersStart.start();
        Binder.joinThreadPool();
    }
}
