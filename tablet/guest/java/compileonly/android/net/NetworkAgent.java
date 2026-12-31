package android.net;

import android.content.Context;
import android.os.Looper;

public abstract class NetworkAgent {
    public NetworkAgent(Context context, Looper looper, String logTag,
            NetworkCapabilities nc, LinkProperties lp, NetworkScore score,
            NetworkAgentConfig config, NetworkProvider provider) {}
    public Network register() { return null; }
    public void markConnected() {}
    public void unregister() {}
    public void sendNetworkCapabilities(NetworkCapabilities nc) {}
    public void sendLinkProperties(LinkProperties lp) {}
    public void onNetworkUnwanted() {}
    public void onValidationStatus(int status, Uri redirectUrl) {}
}
