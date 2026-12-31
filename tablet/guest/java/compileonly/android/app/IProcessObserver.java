package android.app;

public interface IProcessObserver extends android.os.IInterface {
    abstract class Stub extends android.os.Binder implements IProcessObserver {
        public android.os.IBinder asBinder() { return this; }
    }
}
