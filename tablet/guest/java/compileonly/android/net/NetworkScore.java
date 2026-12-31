package android.net;

public final class NetworkScore {
    public static final class Builder {
        public Builder() {}
        public Builder setLegacyInt(int score) { return this; }
        public Builder setTransportPrimary(boolean isPrimary) { return this; }
        public NetworkScore build() { return new NetworkScore(); }
    }
}
