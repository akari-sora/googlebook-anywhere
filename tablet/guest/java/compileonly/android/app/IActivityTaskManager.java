package android.app;

public interface IActivityTaskManager {
    void registerTaskStackListener(ITaskStackListener l) throws android.os.RemoteException;
    java.util.List<ActivityManager.RunningTaskInfo> getTasks(int max, boolean recentsOnly, boolean extras, int display) throws android.os.RemoteException;
    abstract class Stub { public static IActivityTaskManager asInterface(android.os.IBinder b) { return null; } }
}
