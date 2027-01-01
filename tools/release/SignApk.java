import com.android.apksig.ApkSigner;
import java.io.DataInputStream;
import java.io.File;
import java.security.KeyStore;
import java.security.MessageDigest;
import java.security.PrivateKey;
import java.security.cert.X509Certificate;
import java.util.Arrays;
import java.util.HexFormat;
import java.util.List;

// Receive an existing PKCS12 identity through an anonymous pipe, never a command line.
class SignApk {
    public static void main(String[] args) throws Exception {
        try (var in = new DataInputStream(System.in)) {
            char[] pwd = in.readUTF().toCharArray();
            try {
                KeyStore ks = KeyStore.getInstance("PKCS12");
                ks.load(in, pwd);
                var cert = (X509Certificate) ks.getCertificate("dummy");
                var fingerprint = HexFormat.of().formatHex(
                        MessageDigest.getInstance("SHA-256").digest(cert.getEncoded()));
                if (!fingerprint.equals(args[2])) throw new IllegalStateException("Wrong certificate");
                var signer = new ApkSigner.SignerConfig.Builder(
                        "dummy", (PrivateKey) ks.getKey("dummy", pwd), List.of(cert)).build();
                new ApkSigner.Builder(List.of(signer))
                        .setInputApk(new File(args[0])).setOutputApk(new File(args[1]))
                        .setV1SigningEnabled(false).setV2SigningEnabled(true)
                        .setV3SigningEnabled(true).setV4SigningEnabled(false).build().sign();
            } finally {
                Arrays.fill(pwd, '\0');
            }
        }
    }
}
