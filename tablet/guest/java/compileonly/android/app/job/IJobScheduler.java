package android.app.job;

public interface IJobScheduler {
    void registerUserVisibleJobObserver(IUserVisibleJobObserver o) throws android.os.RemoteException;
    abstract class Stub { public static IJobScheduler asInterface(android.os.IBinder b) { return null; } }
}
