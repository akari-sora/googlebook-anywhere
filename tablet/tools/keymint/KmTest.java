import java.io.*;
import java.security.*;
import java.security.spec.*;
import java.util.Arrays;
import javax.crypto.*;
import javax.crypto.spec.*;

/** One use each of the AndroidKeyStore algorithms over KeyMint, inside the guest (app_process, a test tool).
 *  `KmTest create TAG FILE` makes the keys and keeps their outputs; `KmTest use TAG FILE` opens them again. */
public class KmTest {
    static final byte[] TEXT = "keymint test text".getBytes();
    static int failed;

    interface Step { void run() throws Exception; }
    static void step(String name, Step s) {
        try {
            s.run();
            System.out.print(name + "=ok ");
        } catch (Exception e) {
            failed++;
            System.out.print(name + "=FAIL(" + e.getClass().getSimpleName() + ": " + e.getMessage() + ") ");
        }
    }

    static android.security.keystore.KeyGenParameterSpec.Builder spec(String alias, int purposes) {
        return new android.security.keystore.KeyGenParameterSpec.Builder(alias, purposes);
    }

    public static void main(String[] args) throws Exception {
        boolean create = args[0].equals("create");
        String tag = args[1];
        File file = new File(args[2]);
        Class.forName("android.security.keystore2.AndroidKeyStoreProvider").getMethod("install").invoke(null);
        KeyStore ks = KeyStore.getInstance("AndroidKeyStore");
        ks.load(null);
        java.util.HashMap<String, byte[]> kept = new java.util.HashMap<>();
        if (!create) {
            try (ObjectInputStream in = new ObjectInputStream(new FileInputStream(file))) {
                @SuppressWarnings("unchecked") java.util.HashMap<String, byte[]> m = (java.util.HashMap<String, byte[]>) in.readObject();
                kept = m;
            }
        }
        final java.util.HashMap<String, byte[]> k = kept;
        final KeyStore store = ks;

        step("aes-gcm", () -> {
            if (create) {
                KeyGenerator g = KeyGenerator.getInstance("AES", "AndroidKeyStore");
                g.init(spec(tag + "aes", 1 | 2).setKeySize(256).setBlockModes("GCM").setEncryptionPaddings("NoPadding").build());
                SecretKey key = g.generateKey();
                Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
                c.init(Cipher.ENCRYPT_MODE, key);
                k.put("aes", c.doFinal(TEXT));
                k.put("iv", c.getIV());
            }
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            c.init(Cipher.DECRYPT_MODE, (SecretKey) store.getKey(tag + "aes", null), new GCMParameterSpec(128, k.get("iv")));
            if (!Arrays.equals(c.doFinal(k.get("aes")), TEXT)) throw new IllegalStateException("another text");
        });
        step("hmac", () -> {
            if (create) {
                KeyGenerator g = KeyGenerator.getInstance("HmacSHA256", "AndroidKeyStore");
                g.init(spec(tag + "mac", 4).build());
                g.generateKey();
            }
            Mac m = Mac.getInstance("HmacSHA256");
            m.init(store.getKey(tag + "mac", null));
            byte[] out = m.doFinal(TEXT);
            if (create) k.put("mac", out);
            else if (!Arrays.equals(out, k.get("mac"))) throw new IllegalStateException("another MAC");
        });
        step("ec-sign", () -> {
            if (create) {
                KeyPairGenerator g = KeyPairGenerator.getInstance("EC", "AndroidKeyStore");
                g.initialize(spec(tag + "ec", 4 | 8).setAlgorithmParameterSpec(new ECGenParameterSpec("secp256r1")).setDigests("SHA-256").build());
                g.generateKeyPair();
            }
            PublicKey pub = store.getCertificate(tag + "ec").getPublicKey();
            Signature s = Signature.getInstance("SHA256withECDSA");
            s.initSign((PrivateKey) store.getKey(tag + "ec", null));
            s.update(TEXT);
            byte[] now = s.sign();
            if (create) k.put("ecsig", now);
            for (byte[] sig : new byte[][] { now, k.get("ecsig") }) {
                Signature v = Signature.getInstance("SHA256withECDSA");
                v.initVerify(pub);
                v.update(TEXT);
                if (!v.verify(sig)) throw new IllegalStateException("signature does not verify");
            }
        });
        step("ecdh", () -> {
            if (create) {
                KeyPairGenerator g = KeyPairGenerator.getInstance("EC", "AndroidKeyStore");
                g.initialize(spec(tag + "dh", 64).setAlgorithmParameterSpec(new ECGenParameterSpec("secp256r1")).build());
                g.generateKeyPair();
                KeyPairGenerator o = KeyPairGenerator.getInstance("EC");
                o.initialize(new ECGenParameterSpec("secp256r1"));
                k.put("peer", o.generateKeyPair().getPublic().getEncoded());
            }
            KeyAgreement a = KeyAgreement.getInstance("ECDH", "AndroidKeyStore");
            a.init(store.getKey(tag + "dh", null));
            a.doPhase(KeyFactory.getInstance("EC").generatePublic(new X509EncodedKeySpec(k.get("peer"))), true);
            byte[] out = a.generateSecret();
            if (create) k.put("secret", out);
            else if (!Arrays.equals(out, k.get("secret"))) throw new IllegalStateException("another secret");
        });
        step("rsa", () -> {
            if (create) {
                KeyPairGenerator g = KeyPairGenerator.getInstance("RSA", "AndroidKeyStore");
                g.initialize(spec(tag + "rsa", 1 | 2 | 4 | 8).setKeySize(2048).setDigests("SHA-256", "SHA-1")
                        .setSignaturePaddings("PKCS1").setEncryptionPaddings("OAEPPadding").build());
                g.generateKeyPair();
            }
            PublicKey pub = KeyFactory.getInstance("RSA").generatePublic(
                    new X509EncodedKeySpec(store.getCertificate(tag + "rsa").getPublicKey().getEncoded()));
            PrivateKey key = (PrivateKey) store.getKey(tag + "rsa", null);
            javax.crypto.spec.OAEPParameterSpec oaep = new javax.crypto.spec.OAEPParameterSpec("SHA-256", "MGF1",
                    MGF1ParameterSpec.SHA1, PSource.PSpecified.DEFAULT);
            if (create) {
                Cipher e = Cipher.getInstance("RSA/ECB/OAEPWithSHA-256AndMGF1Padding");
                e.init(Cipher.ENCRYPT_MODE, pub, oaep);
                k.put("rsa", e.doFinal(TEXT));
            }
            Cipher d = Cipher.getInstance("RSA/ECB/OAEPWithSHA-256AndMGF1Padding");
            d.init(Cipher.DECRYPT_MODE, key, oaep);
            if (!Arrays.equals(d.doFinal(k.get("rsa")), TEXT)) throw new IllegalStateException("another text");
            Signature s = Signature.getInstance("SHA256withRSA");
            s.initSign(key);
            s.update(TEXT);
            byte[] now = s.sign();
            Signature v = Signature.getInstance("SHA256withRSA");
            v.initVerify(pub);
            v.update(TEXT);
            if (!v.verify(now)) throw new IllegalStateException("signature does not verify");
        });
        if (create) {
            try (ObjectOutputStream out = new ObjectOutputStream(new FileOutputStream(file))) {
                out.writeObject(kept);
            }
        }
        System.out.println(failed == 0 ? "KMTEST " + args[0] + " all ok" : "KMTEST " + args[0] + " " + failed + " FAILED");
        System.exit(failed == 0 ? 0 : 1);   // the binder threads of a guest program do not end by themselves
    }
}
