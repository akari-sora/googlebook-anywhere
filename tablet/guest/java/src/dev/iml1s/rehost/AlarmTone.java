package dev.iml1s.rehost;

import android.content.AttributionSource;
import android.content.ContextWrapper;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.os.RemoteException;
import android.util.Log;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * ro.rh.media_play=alarms (with ro.rh.sound=1): an alarm is heard. The guest has no service that plays files: NullService answers "prepared" and
 * plays nothing, so an alarm shows its card in silence and nobody is told. With this switch a player with the label ALARM plays a plain tone of our
 * own from start() on, three beeps a second, until the program pauses, stops, resets or lets it go, or ends, and never longer than half an hour.
 * Every call is still answered by the silent player, for alarms too (only isPlaying() says yes while it rings). The program's file is not opened,
 * nothing is asked of the host app, and a player with any other label stays as silent as before.
 */
final class AlarmTone extends Binder {
    /** IMediaPlayer's calls as the library of OUR image numbers them; Google's public source has one less before SET_PARAMETER. */
    static final int DISCONNECT = 1, START = 10, STOP = 11, IS_PLAYING = 12, PAUSE = 17, RESET = 21, SET_AUDIO_STREAM_TYPE = 23, SET_LOOPING = 24,
            SET_VOLUME = 25, SET_PARAMETER = 33;
    private static final int KEY_AUDIO_ATTRIBUTES = 1400, STREAM_ALARM = 4;
    private static final int RATE = 48000, PIECE = RATE / 50;               // 20 ms at a time
    private static final int HZ = 880, BEEPS = 3, ON_MS = 150, EVERY_MS = 250, SOFT_MS = 5, PEAK = 16384;
    private static final int EACH = 4;                                      // alarms of one program at once: one tone, the others wait behind it
    private static final int AGAIN_MS = 250, WAIT_MS = 3000;                // the audio server may be starting again: so often, so long
    static int onceMs = 30000, mostMs = 30 * 60000;                         // without and with endless repeat; the test makes them short

    private static final Map<Integer, List<Ring>> ringing = new HashMap<>();    // by program; the first of each is heard

    private final IBinder client, silent;
    private final int uid;
    private final IBinder.DeathRecipient end = this::quiet;
    private boolean alarm, endless;
    private float volume = 1;
    private Ring ring;                                                      // what is heard now

    /** The player that a program gets: the silent one itself without the switch, before the desktop is there and before the first setup is done. */
    static IBinder player(IBinder client, IBinder silent) {
        boolean on = client != null && "alarms".equals(EmulatedStorage.property("ro.rh.media_play")) && "1".equals(EmulatedStorage.property("ro.rh.sound"))
                && "1".equals(EmulatedStorage.property("sys.boot_completed")) && "1".equals(EmulatedStorage.property("persist.sys.device_provisioned"));
        return on ? new AlarmTone(client, silent, getCallingUid()) : silent;
    }

    private AlarmTone(IBinder client, IBinder silent, int uid) {
        this.client = client;
        this.silent = silent;
        this.uid = uid;
        attachInterface(null, "android.media.IMediaPlayer");
    }

    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        boolean known = silent.transact(code, data, reply, flags);          // looks at the interface's name too
        if (code < FIRST_CALL_TRANSACTION || code > SET_PARAMETER) return known;
        try {
            data.setDataPosition(0);
            data.enforceInterface("android.media.IMediaPlayer");
            follow(code, data, reply);
        } catch (RuntimeException e) {                                      // a message that is not what it says: it has its answer already
            Log.w("RhAlarm", "call " + code + " from uid " + uid + ": " + e);
        }
        return known;
    }

    /** Android's library sends the label with every prepare, and repeat and volume with every start. Nothing here waits. */
    private synchronized void follow(int code, Parcel data, Parcel reply) {
        switch (code) {
            case SET_PARAMETER:
                if (data.readInt() == KEY_AUDIO_ATTRIBUTES) label(AudioAttributes.CREATOR.createFromParcel(data).getUsage() == AudioAttributes.USAGE_ALARM);
                break;
            case SET_AUDIO_STREAM_TYPE: label(data.readInt() == STREAM_ALARM); break;
            case SET_LOOPING: endless = data.readInt() != 0; break;
            case SET_VOLUME:
                float v = Math.max(data.readFloat(), data.readFloat());
                if (!(v >= 0)) break;                                       // no number: it stays as loud as it is
                volume = v;
                if (ring != null) ring.volume(v);
                break;
            case START: if (alarm && ring == null) start(); break;
            case PAUSE: case STOP: case DISCONNECT: quiet(); break;
            case RESET:
                quiet();
                alarm = endless = false;
                volume = 1;
                break;
            case IS_PLAYING:
                if (ring != null && reply != null) {
                    reply.setDataPosition(0);
                    reply.writeInt(1);
                }
                break;
            default:
        }
    }

    private void label(boolean isAlarm) {
        alarm = isAlarm;
        if (!alarm) quiet();
    }

    private void start() {
        Ring r = new Ring(endless ? mostMs : onceMs, volume);
        synchronized (ringing) {
            List<Ring> mine = ringing.computeIfAbsent(uid, u -> new ArrayList<>());
            if (mine.size() >= EACH) {
                Log.w("RhAlarm", "uid " + uid + " rings " + mine.size() + " times already");
                return;
            }
            mine.add(r);
        }
        try {
            client.linkToDeath(end, 0);
            ring = r;
            r.start();
        } catch (RemoteException | OutOfMemoryError e) {                    // the program has ended, or there is no thread to be had
            Log.w("RhAlarm", "uid " + uid + ": " + e);
            over(r);
        }
    }

    /** Silent at once; the thread clears up behind itself. */
    private synchronized void quiet() {
        if (ring != null) ring.quiet();
        over(ring);
    }

    /** Once for each ring that was begun: by whoever ends it first. */
    private synchronized void over(Ring r) {
        synchronized (ringing) {
            List<Ring> mine = ringing.get(uid);
            if (mine == null || !mine.remove(r)) return;
            if (mine.isEmpty()) ringing.remove(uid);
        }
        if (ring == r) ring = null;
        try {
            client.unlinkToDeath(end, 0);
        } catch (java.util.NoSuchElementException e) {
            // it has ended already
        }
    }

    private final class Ring extends Thread {
        private final long begun = now(), most;
        private volatile boolean stop;
        private float loud;
        private AudioTrack track;

        Ring(long most, float loud) {
            super("rh-alarm");
            setDaemon(true);
            this.most = most;
            this.loud = loud;
        }

        synchronized void volume(float v) {
            loud = v;
            if (track != null) track.setVolume(v);
        }

        synchronized void quiet() {
            stop = true;
            notifyAll();
            if (track == null) return;
            try {
                track.pause();
                track.flush();
            } catch (RuntimeException e) {                                  // the audio server has ended: silent too
                Log.w("RhAlarm", "uid " + uid + ": " + e);
            }
        }

        @Override
        public void run() {
            long good = begun;
            try {
                short[] second = second();
                for (int at = 0; !stop && now() - begun < most; ) {
                    if (!first()) {
                        again();
                        good = now();
                        continue;
                    }
                    try {
                        if (track == null) open();
                        while (!stop && now() - begun < most) {
                            int n = track.write(second, at, Math.min(PIECE, RATE - at));
                            if (stop) return;
                            if (n <= 0) throw new IllegalStateException("AudioTrack.write " + n);
                            at = (at + n) % RATE;
                            good = now();
                        }
                    } catch (RuntimeException e) {
                        close();
                        if (now() - good > WAIT_MS) throw e;
                        again();
                    }
                }
            } catch (Throwable e) {                                         // an Error too: every stand-in lives in this process
                Log.w("RhAlarm", "uid " + uid + " is not heard: " + e);
            } finally {
                close();
                over(this);
                Log.i("RhAlarm", "uid " + uid + ": quiet after " + (now() - begun) + " ms");
            }
        }

        private boolean first() {
            synchronized (ringing) {
                List<Ring> mine = ringing.get(uid);
                return mine != null && mine.get(0) == this;
            }
        }

        private synchronized void again() throws InterruptedException { if (!stop) wait(AGAIN_MS); }

        /** The label is fixed, and the audio server is told the program's own number, as Android's player does. */
        private void open() {
            AttributionSource asker = new AttributionSource.Builder(uid).build();
            int least = AudioTrack.getMinBufferSize(RATE, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT);
            AudioTrack t = new AudioTrack.Builder()
                    .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM).setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build())
                    .setAudioFormat(new AudioFormat.Builder().setSampleRate(RATE).setEncoding(AudioFormat.ENCODING_PCM_16BIT).setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build())
                    .setBufferSizeInBytes(Math.max(least, 2 * RATE / 5))    // 200 ms
                    .setContext(new ContextWrapper(null) {
                        @Override public AttributionSource getAttributionSource() { return asker; }
                        @Override public int getDeviceId() { return 0; }
                    }).build();
            synchronized (this) {
                track = t;
                t.setVolume(loud);
                t.play();                                                   // told to stop meanwhile: nothing is written any more
            }
            Log.i("RhAlarm", "uid " + uid + ": the plain tone");
        }

        private synchronized void close() {
            if (track != null) track.release();
            track = null;
        }
    }

    private static long now() { return System.nanoTime() / 1000000; }

    /** One second of it: three beeps with soft edges, then a pause. */
    static short[] second() {
        short[] s = new short[RATE];
        for (int i = 0; i < RATE; i++) {
            double ms = i * 1000.0 / RATE, in = ms % EVERY_MS;
            double loud = ms >= BEEPS * EVERY_MS || in >= ON_MS ? 0 : Math.min(1, Math.min(in, ON_MS - in) / SOFT_MS);
            s[i] = (short) (PEAK * loud * Math.sin(2 * Math.PI * HZ * i / RATE));
        }
        return s;
    }
}
