package android.apex;
// compile-only mirror of the ORIGINAL Android 17 interface (framework.jar); not packaged
public interface IApexService extends android.os.IInterface {
    ApexInfo[] getActivePackages() throws android.os.RemoteException; ApexInfo[] getAllPackages() throws android.os.RemoteException;
    ApexSessionInfo[] getSessions() throws android.os.RemoteException; ApexSessionInfo getStagedSessionInfo(int id) throws android.os.RemoteException;
    ApexInfo[] getStagedApexInfos(ApexSessionParams p) throws android.os.RemoteException; void submitStagedSession(ApexSessionParams p, ApexInfoList l) throws android.os.RemoteException;
    void markStagedSessionReady(int id) throws android.os.RemoteException; void markStagedSessionSuccessful(int id) throws android.os.RemoteException;
    void markBootCompleted() throws android.os.RemoteException; long calculateSizeForCompressedApex(CompressedApexInfoList l) throws android.os.RemoteException;
    void reserveSpaceForCompressedApex(CompressedApexInfoList l) throws android.os.RemoteException; void abortStagedSession(int id) throws android.os.RemoteException;
    void revertActiveSessions() throws android.os.RemoteException; void resumeRevertIfNeeded() throws android.os.RemoteException;
    void snapshotCeData(int u, int r, String n) throws android.os.RemoteException; void restoreCeData(int u, int r, String n) throws android.os.RemoteException;
    void destroyDeSnapshots(int r) throws android.os.RemoteException; void destroyCeSnapshots(int u, int r) throws android.os.RemoteException;
    void destroyCeSnapshotsNotSpecified(int u, int[] r) throws android.os.RemoteException; void recollectPreinstalledData() throws android.os.RemoteException;
    ApexInfo installAndActivatePackage(String path, boolean force) throws android.os.RemoteException;
    void stagePackages(java.util.List<String> l) throws android.os.RemoteException; void unstagePackages(java.util.List<String> l) throws android.os.RemoteException;
    abstract class Stub extends android.os.Binder implements IApexService { public android.os.IBinder asBinder() { return this; } }
}
