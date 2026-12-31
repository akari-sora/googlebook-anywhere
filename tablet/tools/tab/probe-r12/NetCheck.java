import android.content.Context;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.os.Looper;
import android.os.SystemClock;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import java.io.DataInputStream;
import java.io.OutputStream;
import java.lang.reflect.Method;
import java.net.HttpURLConnection;
import java.net.InetAddress;
import java.net.URL;
import java.util.Arrays;

/**
 * Guest network check (run as root with app_process from uidump.jar):
 *   app_process64 -cp /data/local/tmp/uidump.jar /system/bin NetCheck [uid ...]
 * Prints one key=value line per fact: the default network and its capabilities, the active
 * network and blocked state for each uid given, a Network-bound HTTP probe (exercises
 * Network.bindSocket -> fwmarkd SELECT_NETWORK), an unbound probe, and a Network-bound DNS lookup.
 */
public final class NetCheck {
    private static final String PROBE = "http://connectivitycheck.gstatic.com/generate_204";

    private static volatile String stage = "start";

    private static void stage(String s) {
        stage = s;
        System.out.println("stage=" + s);
        System.out.flush();
    }

    public static void main(String[] args) throws Exception {
        // Never hang the runner: print where it stood and exit after 50 s.
        Thread wd = new Thread(() -> {
            try { Thread.sleep(50_000); } catch (InterruptedException e) { return; }
            System.out.println("watchdog=timeout stage=" + stage);
            System.out.flush();
            Runtime.getRuntime().halt(3);
        }, "netcheck-watchdog");
        wd.setDaemon(true);
        wd.start();
        Looper.prepareMainLooper();
        // ActivityThread's constructor makes a Handler, so the context is built here on the looper thread
        // (s7 round 3: InvocationTargetException on the worker). The checks then run on a worker while the main
        // looper keeps looping, because DnsResolver waits for its answer fd on the main thread's MessageQueue.
        stage("context");
        Class<?> atCls = Class.forName("android.app.ActivityThread");
        java.lang.reflect.Constructor<?> ctor = atCls.getDeclaredConstructor();
        ctor.setAccessible(true);
        Object at = ctor.newInstance();
        Context sys = (Context) atCls.getMethod("getSystemContext").invoke(at);
        // Calls that check the calling package need one that belongs to uid 2000: the system context says
        // "android" (s8: SecurityException "Package android does not belong to 2000").
        Context ctx = new android.content.ContextWrapper(sys) {
            @Override public String getOpPackageName() { return "com.android.shell"; }
            @Override public String getPackageName() { return "com.android.shell"; }
            @Override public String getAttributionTag() { return null; }
            @Override public Context getApplicationContext() { return this; }
        };
        final Context fctx = ctx;
        Thread worker = new Thread(() -> {
            try {
                check(fctx, args);
            } catch (Throwable t) {
                System.out.println("netcheck=error stage=" + stage + " " + t);
            }
            System.out.flush();
            Runtime.getRuntime().halt(0);
        }, "netcheck");
        worker.start();
        Looper.loop();
    }

    private static void check(Context ctx, String[] args) throws Exception {
        boolean reeval = args.length > 0 && "--reeval".equals(args[0]);
        if (reeval) args = Arrays.copyOfRange(args, 1, args.length);
        ConnectivityManager cm;
        try {
            Object binder = Class.forName("android.os.ServiceManager").getMethod("getService", String.class)
                    .invoke(null, "connectivity");
            Class<?> icm = Class.forName("android.net.IConnectivityManager");
            Object svc = Class.forName("android.net.IConnectivityManager$Stub").getMethod("asInterface",
                    android.os.IBinder.class).invoke(null, binder);
            java.lang.reflect.Constructor<ConnectivityManager> k =
                    ConnectivityManager.class.getDeclaredConstructor(Context.class, icm);
            k.setAccessible(true);
            cm = k.newInstance(ctx, svc);
            System.out.println("cm=shell-package");
        } catch (Throwable e) {
            System.out.println("cm=system-context (" + e + ")");
            cm = (ConnectivityManager) ctx.getSystemService(Context.CONNECTIVITY_SERVICE);
        }
        stage("default-network");

        Network net = cm.getActiveNetwork();
        System.out.println("active_network=" + net);
        try {
            uidFacts(cm, net, args);
        } catch (Throwable e) {
            System.out.println("uid_facts=error " + e);
        }
        if (reeval && net != null) {
            // Ask NetworkMonitor to evaluate again (e.g. after captive_portal_mode changed), then wait for VALIDATED.
            stage("reeval");
            long t0 = SystemClock.elapsedRealtime();
            boolean v = false;
            try {
                cm.reportNetworkConnectivity(net, false);
                while (SystemClock.elapsedRealtime() - t0 < 12_000) {
                    NetworkCapabilities nc = cm.getNetworkCapabilities(net);
                    if (nc != null && nc.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED)) { v = true; break; }
                    Thread.sleep(250);
                }
                System.out.println("validated_after_reeval=" + v + " ms=" + (SystemClock.elapsedRealtime() - t0));
            } catch (Throwable e) {
                System.out.println("validated_after_reeval=error " + e);
            }
        }
        stage("dnsproxyd");
        dnsProxyProbe(net);
        stage("bound-probes");
        if (net != null) {
            long t0 = SystemClock.elapsedRealtime();
            try {
                HttpURLConnection c = (HttpURLConnection) net.openConnection(new URL(PROBE));
                c.setConnectTimeout(8000);
                c.setReadTimeout(8000);
                int code = c.getResponseCode();
                c.disconnect();
                System.out.println("bound_http=" + code + " ms=" + (SystemClock.elapsedRealtime() - t0));
            } catch (Throwable e) {
                System.out.println("bound_http=error " + e + " ms=" + (SystemClock.elapsedRealtime() - t0));
            }
            t0 = SystemClock.elapsedRealtime();
            try {
                InetAddress[] as = net.getAllByName("example.com");
                System.out.println("bound_dns=" + as.length + " ms=" + (SystemClock.elapsedRealtime() - t0));
            } catch (Throwable e) {
                System.out.println("bound_dns=error " + e + " ms=" + (SystemClock.elapsedRealtime() - t0));
            }
        }
        stage("unbound-probe");
        long t0 = SystemClock.elapsedRealtime();
        try {
            HttpURLConnection c = (HttpURLConnection) new URL(PROBE).openConnection();
            c.setConnectTimeout(8000);
            c.setReadTimeout(8000);
            int code = c.getResponseCode();
            c.disconnect();
            System.out.println("unbound_http=" + code + " ms=" + (SystemClock.elapsedRealtime() - t0));
        } catch (Throwable e) {
            System.out.println("unbound_http=error " + e + " ms=" + (SystemClock.elapsedRealtime() - t0));
        }
        System.out.println("args=" + Arrays.toString(args));
        stage("done");
        System.out.flush();
    }

    private static void uidFacts(ConnectivityManager cm, Network net, String[] args) throws Exception {
        if (net != null) {
            NetworkCapabilities nc = cm.getNetworkCapabilities(net);
            System.out.println("wifi=" + (nc != null && nc.hasTransport(NetworkCapabilities.TRANSPORT_WIFI))
                    + " internet=" + (nc != null && nc.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET))
                    + " validated=" + (nc != null && nc.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED))
                    + " not_metered=" + (nc != null && nc.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED)));
        }

        // getActiveNetworkForUid(uid) applies the uid's blocked reasons (a uid in the background on a
        // metered network may legitimately get null); the ignoreBlocked variant shows the default network.
        Method forUid = ConnectivityManager.class.getMethod("getActiveNetworkForUid", int.class);
        Method forUidAll = ConnectivityManager.class.getMethod("getActiveNetworkForUid", int.class, boolean.class);
        Method blocked = null;
        try {
            blocked = ConnectivityManager.class.getMethod("isUidNetworkingBlocked", int.class, boolean.class);
        } catch (NoSuchMethodException e) {
            System.out.println("isUidNetworkingBlocked=unavailable");
        }
        for (String a : args) {
            int uid = Integer.parseInt(a);
            Object n = forUid.invoke(cm, uid);
            String b = blocked == null ? "?" : String.valueOf(blocked.invoke(cm, uid, true));
            System.out.println("uid=" + uid + " active_network=" + n + " default_ignoring_blocked="
                    + forUidAll.invoke(cm, uid, true) + " blocked_metered=" + b);
        }

    }

    /** DnsResolver's own native pair, called by hand: NetworkUtils.resNetworkQuery returns the dnsproxyd fd; poll
     *  it, then read the first 4 bytes ourselves, and separately let NetworkUtils.resNetworkResult read a second
     *  query's fd after a pause. Tells "no bytes ever came" from "the looper read too early" (s8: EAGAIN). */
    private static void fdLevelProbe(Network net) {
        try {
            Class<?> nu = Class.forName("android.net.NetworkUtils");
            Method q = null, r = null;
            for (Method m : nu.getDeclaredMethods()) {
                if (m.getName().equals("resNetworkQuery")) q = m;
                if (m.getName().equals("resNetworkResult")) r = m;
            }
            if (q == null || r == null) { System.out.println("fd_probe=no NetworkUtils natives"); return; }
            q.setAccessible(true); r.setAccessible(true);
            System.out.println("fd_probe_sig=" + Arrays.toString(q.getParameterTypes()));
            Object handle = q.getParameterTypes()[0] == long.class ? (Object) net.getNetworkHandle()
                    : (Object) (Integer) Network.class.getMethod("getNetId").invoke(net);
            java.io.FileDescriptor fd = (java.io.FileDescriptor) q.invoke(null, handle, "example.com", 1, 1, 0);
            long t0 = SystemClock.elapsedRealtime();
            android.system.StructPollfd p = new android.system.StructPollfd();
            p.fd = fd; p.events = (short) android.system.OsConstants.POLLIN;
            int n = android.system.Os.poll(new android.system.StructPollfd[]{p}, 5000);
            int fl = android.system.Os.fcntlInt(fd, android.system.OsConstants.F_GETFL, 0);
            byte[] b = new byte[8];
            String rd;
            try {
                int got = android.system.Os.read(fd, b, 0, 8);
                rd = "read=" + got + " bytes=" + String.format("%02x%02x%02x%02x %02x%02x%02x%02x",
                        b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
            } catch (android.system.ErrnoException e) {
                rd = "read_errno=" + e.errno;
            }
            System.out.println("fd_probe poll=" + n + " revents=0x" + Integer.toHexString(p.revents) + " nonblock="
                    + ((fl & android.system.OsConstants.O_NONBLOCK) != 0) + " " + rd + " ms="
                    + (SystemClock.elapsedRealtime() - t0));
            android.system.Os.close(fd);
            java.io.FileDescriptor fd2 = (java.io.FileDescriptor) q.invoke(null, handle, "example.com", 1, 1, 0);
            Thread.sleep(500);
            try {
                Object resp = r.invoke(null, fd2);
                System.out.println("fd_probe_result_after_500ms=ok " + resp);
            } catch (java.lang.reflect.InvocationTargetException e) {
                System.out.println("fd_probe_result_after_500ms=" + e.getCause());
            }
        } catch (Throwable e) {
            System.out.println("fd_probe=error " + e);
        }
    }

    /** A DNS query (IN A, RD) for `name`. */
    private static byte[] query(String name) {
        java.io.ByteArrayOutputStream b = new java.io.ByteArrayOutputStream();
        b.write(0x12); b.write(0x34); b.write(0x01); b.write(0x00);
        b.write(0); b.write(1); b.write(0); b.write(0); b.write(0); b.write(0); b.write(0); b.write(0);
        for (String label : name.split("\\.")) {
            b.write(label.length());
            for (char c : label.toCharArray()) b.write(c);
        }
        b.write(0); b.write(0); b.write(1); b.write(0); b.write(1);
        return b.toByteArray();
    }

    /** The host dnsproxyd's answer to one resnsend (example.com A) per netId form: plain 0, the guest netId, and
     *  both with NETID_USE_LOCAL_NAMESERVERS. Prints the 4-byte result (an answer length or -errno). */
    private static void dnsProxyProbe(Network net) {
        String b64 = android.util.Base64.encodeToString(query("example.com"), android.util.Base64.NO_WRAP);
        // NetworkMonitor's own probe name too (s7: its lookups failed while example.com answered here).
        String b64nm = android.util.Base64.encodeToString(query("connectivitycheck.gstatic.com"), android.util.Base64.NO_WRAP);
        long gid = 0;
        if (net != null) {
            try { gid = (Integer) Network.class.getMethod("getNetId").invoke(net); } catch (Throwable e) { gid = 0; }
        }
        long flag = 0x80000000L;
        long[] ids = gid != 0 ? new long[]{0, gid, gid | flag, flag} : new long[]{0, flag};
        for (long id : ids) {
            long t0 = SystemClock.elapsedRealtime();
            String res;
            try (LocalSocket ls = new LocalSocket()) {
                ls.connect(new LocalSocketAddress("/dev/socket/dnsproxyd", LocalSocketAddress.Namespace.FILESYSTEM));
                ls.setSoTimeout(5000);
                OutputStream os = ls.getOutputStream();
                os.write(("resnsend 0 " + id + " " + b64 + "\0").getBytes("US-ASCII"));
                os.flush();
                ls.shutdownOutput();
                DataInputStream in = new DataInputStream(ls.getInputStream());
                int r = in.readInt();
                res = "result=" + r;
            } catch (Throwable e) {
                res = "error " + e;
            }
            System.out.println("dnsproxyd_resnsend netid=" + id + " " + res + " ms=" + (SystemClock.elapsedRealtime() - t0));
        }
        for (long id : ids) {
            String res;
            try (LocalSocket ls = new LocalSocket()) {
                ls.connect(new LocalSocketAddress("/dev/socket/dnsproxyd", LocalSocketAddress.Namespace.FILESYSTEM));
                ls.setSoTimeout(5000);
                ls.getOutputStream().write(("resnsend 0 " + id + " " + b64nm + "\0").getBytes("US-ASCII"));
                ls.shutdownOutput();
                res = "result=" + new DataInputStream(ls.getInputStream()).readInt();
            } catch (Throwable e) {
                res = "error " + e;
            }
            System.out.println("dnsproxyd_resnsend_gstatic netid=" + id + " " + res);
        }
        // bionic's getaddrinfo command for the same netIds: the reply starts with a 4-byte ASCII code (222 = result).
        for (long id : ids) {
            long t0 = SystemClock.elapsedRealtime();
            String res;
            try (LocalSocket ls = new LocalSocket()) {
                ls.connect(new LocalSocketAddress("/dev/socket/dnsproxyd", LocalSocketAddress.Namespace.FILESYSTEM));
                ls.setSoTimeout(5000);
                OutputStream os = ls.getOutputStream();
                os.write(("getaddrinfo example.com ^ 1024 0 1 0 " + id + "\0").getBytes("US-ASCII"));
                os.flush();
                DataInputStream in = new DataInputStream(ls.getInputStream());
                byte[] code = new byte[4];
                in.readFully(code);
                res = "code=" + new String(code, 0, 3, "US-ASCII");
                if (!res.equals("code=222")) {
                    try { res += " eai=" + in.readInt(); } catch (Throwable e) { res += " (no eai)"; }
                }
            } catch (Throwable e) {
                res = "error " + e;
            }
            System.out.println("dnsproxyd_getaddrinfo netid=" + id + " " + res + " ms=" + (SystemClock.elapsedRealtime() - t0));
        }
        // The framework path NetworkMonitor uses: DnsResolver.rawQuery on the network.
        if (net != null) {
            for (int flags : new int[]{0, 4}) {
                final java.util.concurrent.CountDownLatch done = new java.util.concurrent.CountDownLatch(1);
                final String[] out = {"timeout"};
                long t0 = SystemClock.elapsedRealtime();
                try {
                    android.net.DnsResolver.getInstance().rawQuery(net, flags == 0 ? "example.com"
                            : "connectivitycheck.gstatic.com", android.net.DnsResolver.CLASS_IN,
                            android.net.DnsResolver.TYPE_A, flags, Runnable::run, null,
                            new android.net.DnsResolver.Callback<byte[]>() {
                                @Override public void onAnswer(byte[] answer, int rcode) {
                                    out[0] = "answer rcode=" + rcode + " bytes=" + answer.length; done.countDown();
                                }
                                @Override public void onError(android.net.DnsResolver.DnsException e) {
                                    out[0] = "error code=" + e.code + " " + e.getCause(); done.countDown();
                                }
                            });
                    done.await(6, java.util.concurrent.TimeUnit.SECONDS);
                } catch (Throwable e) {
                    out[0] = "threw " + e;
                }
                System.out.println("dnsresolver_raw flags=" + flags + " " + out[0] + " ms=" + (SystemClock.elapsedRealtime() - t0));
            }
            // NetworkMonitor's exact call: query(network, host, FLAG_EMPTY) = A and/or AAAA by the network's families.
            final java.util.concurrent.CountDownLatch done = new java.util.concurrent.CountDownLatch(1);
            final String[] out = {"timeout"};
            long t0 = SystemClock.elapsedRealtime();
            try {
                android.net.DnsResolver.getInstance().query(net, "connectivitycheck.gstatic.com", 0, Runnable::run, null,
                        new android.net.DnsResolver.Callback<java.util.List<InetAddress>>() {
                            @Override public void onAnswer(java.util.List<InetAddress> answer, int rcode) {
                                out[0] = "answer rcode=" + rcode + " addrs=" + answer.size(); done.countDown();
                            }
                            @Override public void onError(android.net.DnsResolver.DnsException e) {
                                out[0] = "error code=" + e.code + " " + e.getCause(); done.countDown();
                            }
                        });
                done.await(6, java.util.concurrent.TimeUnit.SECONDS);
            } catch (Throwable e) {
                out[0] = "threw " + e;
            }
            System.out.println("dnsresolver_query_addrconfig " + out[0] + " ms=" + (SystemClock.elapsedRealtime() - t0));
            fdLevelProbe(net);
        }
    }
}
