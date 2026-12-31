package android.net;

public final class NetworkAgentConfig {
    public static final class Builder {
        public Builder() {}
        public Builder setLegacyType(int legacyType) { return this; }
        public Builder setLegacyTypeName(String legacyTypeName) { return this; }
        public Builder setExplicitlySelected(boolean explicitlySelected) { return this; }
        public Builder setUnvalidatedConnectivityAcceptable(boolean acceptable) { return this; }
        public Builder setNat64DetectionEnabled(boolean enabled) { return this; }
        public NetworkAgentConfig build() { return new NetworkAgentConfig(); }
    }
}
