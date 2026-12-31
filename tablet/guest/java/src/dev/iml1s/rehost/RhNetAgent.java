package dev.iml1s.rehost;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.IpPrefix;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkAgent;
import android.net.NetworkAgentConfig;
import android.net.NetworkCapabilities;
import android.net.NetworkProvider;
import android.net.NetworkScore;
import android.net.RouteInfo;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.ServiceManager;
import android.os.SystemClock;
import android.util.Log;
import java.lang.reflect.Method;
import java.net.InetAddress;
import java.util.Arrays;
import java.util.Collections;

/**
 * Boundary default network for the guest framework. The guest has no WLAN hardware, so its
 * ConnectivityService never sees a network: getActiveNetwork() is null for every uid, the setup
 * wizard can only go offline and the Terminal installer reports "no network". Sockets already
 * reach the internet through the host app (host dnsproxyd / fwmarkd passthrough in tawcroot), so
 * this registers one connected TRANSPORT_WIFI network that stands for that host connectivity.
 * NetworkMonitor validates it with its normal probes; tawcroot sends the probes' Network-bound
 * sockets to the host as unbound (fwmark_guest.h).
 *
 * Metered on purpose (no NOT_METERED), as in rehost-r5e: unmetered-only Play / GMS background
 * downloads would otherwise start on a memory-tight host; Kernarium marks its VirtWifi metered too.
 * With ro.rh.term_wifi=1 it is not metered while the Terminal is being installed (TermWifi).
 *
 * With ro.rh.net_renew=1 the network goes when Android has cut the app's connections behind another app, and a new one comes when it
 * lets them through again (network(), called by MotionInjector in the same process: needs standins_one). A connection begun in
 * between only waits, longer with every try; a program that hears of a new network drops it and asks again.
 *
 * Origin: rehost-r5e commit 0f6bee1 (standalone process). Here it runs as a thread of the Wi-Fi stand-in
 * (NullService "wifi", service rhwifi on the Tab) or of CombinedStandins (--netagent), so it needs no extra guest
 * service or overlay change. ro.rh.netagent=0 turns it off.
 */
public final class RhNetAgent {
    private static final String TAG = "RhNetAgent";

    public static void main(String[] args) throws Exception {
        run();
    }

    private static final java.util.concurrent.atomic.AtomicBoolean STARTED = new java.util.concurrent.atomic.AtomicBoolean();

    /** ro.rh.netagent=0 turns the guest network off (A/B runs); anything else, or unset, leaves it on. */
    public static boolean enabled() {
        try {
            Object v = Class.forName("android.os.SystemProperties").getMethod("get", String.class, String.class)
                    .invoke(null, "ro.rh.netagent", "1");
            return !"0".equals(v);
        } catch (Throwable t) {
            return true;
        }
    }

    /** Starts the agent on its own daemon thread, once per process; failures are logged, never thrown. */
    public static void start() {
        if (!STARTED.compareAndSet(false, true)) return;
        Thread t = new Thread(() -> {
            try {
                run();
            } catch (Throwable e) {
                Log.e(TAG, "agent failed", e);
                System.err.println("rhnetagent: failed: " + e);
            }
        }, "rhnetagent");
        t.setDaemon(true);
        t.start();
    }

    private interface Maker { NetworkAgent make() throws Exception; }

    private static volatile Handler handler;    // of the agent's thread; null until the first network is there
    private static Maker maker;                 // these three: that thread, and TermWifi's under the lock
    private static NetworkAgent agent;          // null while the network is gone
    private static boolean unmetered;           // TermWifi's word, for the next network too

    /** The app says that Android lets nothing of it out any more, or that it does again. Before the first network there is nothing to renew. */
    static void network(boolean there) {
        Handler h = handler;
        if (h != null) h.post(() -> renew(there));
    }

    private static final Runnable again = () -> renew(true);

    private static synchronized void renew(boolean there) {
        Handler h = handler;
        if (h != null) h.removeCallbacks(again);
        NetworkAgent old = agent;
        try {
            agent = there ? maker.make() : null;    // the new one first: when the word "gone" never came, nobody is without a network
        } catch (Exception e) {
            Log.e(TAG, "no new network", e);
            if (h != null) h.postDelayed(again, 2000);      // without one the guest would stay cut off for good
            return;
        }
        if (old != null) old.unregister();
        if (!there) say("the app is behind another one and cut off: no network");
    }

    private static synchronized void unmetered(boolean on) throws Exception {
        if (agent != null) agent.sendNetworkCapabilities(buildCapabilities(on));
        unmetered = on;     // only once it is told: TermWifi does not take back a word that failed
    }

    private static void say(String msg) {
        Log.i(TAG, msg);
        System.err.println("rhnetagent: " + msg);
    }

    private static void run() throws Exception {
        long t0 = SystemClock.elapsedRealtime();
        // checkService, not getService: no lazy-start request to init on every poll.
        while (ServiceManager.checkService("connectivity") == null) {
            Thread.sleep(500);
        }
        // Let ConnectivityService finish systemReady() / NetworkStack binding before registering.
        Thread.sleep(1000);

        if (Looper.getMainLooper() == null) {
            Looper.prepareMainLooper();
        } else {
            Looper.prepare();
        }
        Looper looper = Looper.myLooper();

        Context ctx = systemContext();
        say("system context ready after " + (SystemClock.elapsedRealtime() - t0) + " ms");
        ConnectivityManager cm = (ConnectivityManager) ctx.getSystemService(Context.CONNECTIVITY_SERVICE);

        LinkProperties lp = buildLinkProperties();
        NetworkScore score = new NetworkScore.Builder()
                .setLegacyInt(60)
                .setTransportPrimary(true)
                .build();
        NetworkAgentConfig cfg = new NetworkAgentConfig.Builder()
                .setLegacyType(ConnectivityManager.TYPE_WIFI)
                .setLegacyTypeName("WIFI")
                .setExplicitlySelected(false)
                .setUnvalidatedConnectivityAcceptable(true)
                .build();

        NetworkProvider provider = new NetworkProvider(ctx, looper, "RhNetProvider");
        ConnectivityManager.class.getMethod("registerNetworkProvider", NetworkProvider.class).invoke(cm, provider);

        maker = () -> {
            NetworkAgent a = new NetworkAgent(ctx, looper, TAG, buildCapabilities(unmetered), lp, score, cfg, provider) {
                @Override
                public void onNetworkUnwanted() {
                    say("onNetworkUnwanted");
                }

                @Override
                public void onValidationStatus(int status, Uri redirectUrl) {
                    // NetworkAgent.VALIDATION_STATUS_VALID = 1, VALIDATION_STATUS_NOT_VALID = 2
                    say("onValidationStatus status=" + status + (status == 1 ? " (valid)" : " (not valid)")
                            + " url=" + redirectUrl + " elapsed_ms=" + (SystemClock.elapsedRealtime() - t0));
                }
            };
            Network net = a.register();
            a.markConnected();
            say("registered and connected default network " + net + " (wlan0, " + (unmetered ? "not metered" : "metered") + ") after "
                    + (SystemClock.elapsedRealtime() - t0) + " ms, uptime_ms=" + SystemClock.uptimeMillis());
            return a;
        };
        renew(true);
        if (agent == null) return;
        handler = new Handler(looper);
        if (TermWifi.enabled()) TermWifi.start(RhNetAgent::unmetered);
        Looper.loop();
    }

    /** A system Context without ActivityThread.attach(): no Application, no ActivityManager calls. */
    static Context systemContext() throws Exception {
        Class<?> atCls = Class.forName("android.app.ActivityThread");
        java.lang.reflect.Constructor<?> c = atCls.getDeclaredConstructor();
        c.setAccessible(true);
        Object at = c.newInstance();
        return (Context) atCls.getMethod("getSystemContext").invoke(at);
    }

    private static NetworkCapabilities buildCapabilities(boolean unmetered) throws Exception {
        Class<?> bCls = Class.forName("android.net.NetworkCapabilities$Builder");
        Object b = bCls.getConstructor().newInstance();
        Method addTransport = bCls.getMethod("addTransportType", int.class);
        Method addCap = bCls.getMethod("addCapability", int.class);
        addTransport.invoke(b, NetworkCapabilities.TRANSPORT_WIFI);
        int[] caps = {
            NetworkCapabilities.NET_CAPABILITY_INTERNET,
            NetworkCapabilities.NET_CAPABILITY_NOT_RESTRICTED,
            NetworkCapabilities.NET_CAPABILITY_TRUSTED,
            NetworkCapabilities.NET_CAPABILITY_NOT_VPN,
            NetworkCapabilities.NET_CAPABILITY_FOREGROUND,
            NetworkCapabilities.NET_CAPABILITY_NOT_ROAMING,
            NetworkCapabilities.NET_CAPABILITY_NOT_CONGESTED,
            NetworkCapabilities.NET_CAPABILITY_NOT_SUSPENDED,
            capConst("NET_CAPABILITY_NOT_VCN_MANAGED", 28),
            capConst("NET_CAPABILITY_NOT_BANDWIDTH_CONSTRAINED", 37),
        };
        for (int c : caps) addCap.invoke(b, c);
        if (unmetered) addCap.invoke(b, NetworkCapabilities.NET_CAPABILITY_NOT_METERED);
        bCls.getMethod("setLinkDownstreamBandwidthKbps", int.class).invoke(b, 100000);
        bCls.getMethod("setLinkUpstreamBandwidthKbps", int.class).invoke(b, 100000);
        bCls.getMethod("setSignalStrength", int.class).invoke(b, -50);
        return (NetworkCapabilities) bCls.getMethod("build").invoke(b);
    }

    private static int capConst(String name, int fallback) {
        try {
            return NetworkCapabilities.class.getField(name).getInt(null);
        } catch (Throwable t) {
            return fallback;
        }
    }

    private static LinkProperties buildLinkProperties() throws Exception {
        // Placeholder addressing: the guest never routes by it. Sockets leave through the host app.
        LinkProperties lp = new LinkProperties();
        lp.setInterfaceName("wlan0");
        lp.setMtu(1500);
        LinkAddress la = LinkAddress.class.getConstructor(String.class).newInstance("192.168.1.100/24");
        lp.setLinkAddresses(Collections.singletonList(la));
        IpPrefix defPrefix = new IpPrefix(InetAddress.getByName("0.0.0.0"), 0);
        RouteInfo defRoute = RouteInfo.class
                .getConstructor(IpPrefix.class, InetAddress.class, String.class, int.class)
                .newInstance(defPrefix, InetAddress.getByName("192.168.1.1"), "wlan0", RouteInfo.RTN_UNICAST);
        lp.addRoute(defRoute);
        lp.setDnsServers(Arrays.asList(
                InetAddress.getByName("1.1.1.1"),
                InetAddress.getByName("8.8.8.8")));
        return lp;
    }
}
