package android.app;

public interface IActivityManager {
    void registerProcessObserver(IProcessObserver o) throws android.os.RemoteException;
    abstract class Stub { public static IActivityManager asInterface(android.os.IBinder b) { return null; } }
}
