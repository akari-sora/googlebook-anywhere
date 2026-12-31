package dev.iml1s.rehost;

import android.apex.ApexInfo;
import android.apex.ApexInfoList;
import android.apex.ApexSessionInfo;
import android.apex.ApexSessionParams;
import android.apex.CompressedApexInfoList;
import android.os.ServiceManager;
import java.io.File;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Boundary "apexservice" (rehost): APEXes are pre-flattened under /apex (no loop/dm mounts in an app sandbox), so the
 * original apexd cannot run. This serves the same read-only answers apexd would give for an all-factory, no-session
 * device from /apex/apex-info-list.xml, through the ORIGINAL android.apex.IApexService.Stub (original marshaling).
 */
public final class ApexStub extends android.apex.IApexService.Stub {
    private final ApexInfo[] infos;

    ApexStub() throws Exception {
        String xml = new String(Files.readAllBytes(new File("/apex/apex-info-list.xml").toPath()), "UTF-8");
        Matcher m = Pattern.compile("<apex-info ([^>]*)>").matcher(xml);
        List<ApexInfo> l = new ArrayList<>();
        while (m.find()) {
            String a = m.group(1);
            ApexInfo i = new ApexInfo();
            i.moduleName = attr(a, "moduleName");
            i.modulePath = attr(a, "modulePath");
            i.preinstalledModulePath = attr(a, "preinstalledModulePath");
            i.versionCode = Long.parseLong(attr(a, "versionCode"));
            i.versionName = attr(a, "versionName");
            i.isFactory = true;
            i.isActive = true;
            String p = attr(a, "partition");
            i.partition = (byte) ("SYSTEM_EXT".equals(p) ? 1 : "PRODUCT".equals(p) ? 2 : "VENDOR".equals(p) ? 3 : "ODM".equals(p) ? 4 : 0);
            i.hasClassPathJars = new File("/apex/" + i.moduleName + "/etc/classpaths").isDirectory();
            l.add(i);
        }
        infos = l.toArray(new ApexInfo[0]);
    }

    private static String attr(String a, String k) {
        Matcher m = Pattern.compile(k + "=\"([^\"]*)\"").matcher(a);
        return m.find() ? m.group(1) : "";
    }

    public static void main(String[] args) throws Exception {
        ApexStub s = new ApexStub();
        ServiceManager.addService("apexservice", s);
        System.out.println("rhapexd: apexservice registered with " + s.infos.length + " active factory APEXes");
        android.os.Binder.joinThreadPool();
    }

    @Override public ApexInfo[] getActivePackages() { return infos; }
    @Override public ApexInfo[] getAllPackages() { return infos; }
    @Override public ApexSessionInfo[] getSessions() { return new ApexSessionInfo[0]; }
    @Override public ApexSessionInfo getStagedSessionInfo(int id) { ApexSessionInfo s = new ApexSessionInfo(); s.sessionId = id; s.isUnknown = true; return s; }
    @Override public ApexInfo[] getStagedApexInfos(ApexSessionParams p) { return new ApexInfo[0]; }
    @Override public void submitStagedSession(ApexSessionParams p, ApexInfoList l) { throw new UnsupportedOperationException("staged APEX updates are not supported in the rehost"); }
    @Override public void markStagedSessionReady(int id) { }
    @Override public void markStagedSessionSuccessful(int id) { }
    @Override public void markBootCompleted() { }
    @Override public long calculateSizeForCompressedApex(CompressedApexInfoList l) { return 0; }
    @Override public void reserveSpaceForCompressedApex(CompressedApexInfoList l) { }
    @Override public void abortStagedSession(int id) { }
    @Override public void revertActiveSessions() { }
    @Override public void resumeRevertIfNeeded() { }
    @Override public void snapshotCeData(int u, int r, String n) { }
    @Override public void restoreCeData(int u, int r, String n) { }
    @Override public void destroyDeSnapshots(int r) { }
    @Override public void destroyCeSnapshots(int u, int r) { }
    @Override public void destroyCeSnapshotsNotSpecified(int u, int[] r) { }
    @Override public void recollectPreinstalledData() { }
    @Override public ApexInfo installAndActivatePackage(String path, boolean force) { throw new UnsupportedOperationException("APEX install is not supported in the rehost"); }
    @Override public void stagePackages(List<String> l) { }
    @Override public void unstagePackages(List<String> l) { }
}
