// The key patched games are signed with: made once on this phone
package com.yassernull.robiangameturbo.core.patch

import com.android.apksig.ApkSigner
import com.android.apksig.ApkVerifier
import com.yassernull.robiangameturbo.R
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.File
import java.math.BigInteger
import java.security.KeyFactory
import java.security.KeyPairGenerator
import java.security.MessageDigest
import java.security.PrivateKey
import java.security.PublicKey
import java.security.SecureRandom
import java.security.Signature
import java.security.cert.CertificateFactory
import java.security.cert.X509Certificate
import java.security.spec.PKCS8EncodedKeySpec

private const val NAME = "Robian Game Turbo"

internal class ApkKey private constructor(private val key: PrivateKey, val certificate: X509Certificate) {
    /** SHA-256 of the certificate, by which Android tells signers apart. */
    val digest: String get() = MessageDigest.getInstance("SHA-256").digest(certificate.encoded).toHex()

    fun sign(input: File, output: File) {
        val signer = ApkSigner.SignerConfig.Builder("ROBIAN", key, listOf(certificate)).build()
        ApkSigner.Builder(listOf(signer)).setInputApk(input).setOutputApk(output)
            .setAlignmentPreserved(true).setV4SigningEnabled(false).build().sign()
        val result = ApkVerifier.Builder(output).build().verify()
        check(result.isVerified && result.signerCertificates == listOf(certificate)) { "The signature is not accepted: ${result.errors}" }
    }

    companion object {
        /** The key in [file], made on first use. A lost key means that games signed with it can no longer be updated. */
        @Synchronized
        fun of(file: File): ApkKey {
            if (!file.isFile) {
                val part = File(file.path + ".part")
                val pair = KeyPairGenerator.getInstance("RSA").apply { initialize(2048, SecureRandom()) }.generateKeyPair()
                DataOutputStream(part.outputStream()).use { out ->
                    for (bytes in listOf(pair.private.encoded, certificate(pair.private, pair.public))) {
                        out.writeInt(bytes.size)
                        out.write(bytes)
                    }
                }
                if (!part.renameTo(file)) throw PatchException(R.string.patch_error_key)
            }
            return DataInputStream(file.inputStream()).use { input ->
                fun next() = ByteArray(input.readInt()).also(input::readFully)
                val key = KeyFactory.getInstance("RSA").generatePrivate(PKCS8EncodedKeySpec(next()))
                ApkKey(key, CertificateFactory.getInstance("X.509").generateCertificate(next().inputStream()) as X509Certificate)
            }
        }

        // A self-signed certificate, written by hand: Android has no public class that makes one from a key of ours.
        private fun certificate(key: PrivateKey, public: PublicKey): ByteArray {
            val algorithm = der(0x30, der(0x06, byteArrayOf(0x2A, 0x86.toByte(), 0x48, 0x86.toByte(), 0xF7.toByte(), 0x0D, 1, 1, 11)), der(0x05)) // SHA256 with RSA
            val name = der(0x30, der(0x31, der(0x30, der(0x06, byteArrayOf(0x55, 4, 3)), der(0x0C, NAME.toByteArray()))))
            val valid = der(0x30, der(0x17, "200101000000Z".toByteArray()), der(0x18, "21200101000000Z".toByteArray()))
            val serial = der(0x02, BigInteger(63, SecureRandom()).add(BigInteger.ONE).toByteArray())
            val body = der(0x30, serial, algorithm, name, valid, name, public.encoded)
            val signature = Signature.getInstance("SHA256withRSA").run {
                initSign(key)
                update(body)
                sign()
            }
            return der(0x30, body, algorithm, der(0x03, byteArrayOf(0), signature))
        }

        private fun der(tag: Int, vararg parts: ByteArray): ByteArray {
            val out = ByteArrayOutputStream()
            val size = parts.sumOf { it.size }
            out.write(tag)
            when {
                size < 0x80 -> out.write(size)

                size < 0x100 -> out.write(byteArrayOf(0x81.toByte(), size.toByte()))

                else -> out.write(byteArrayOf(0x82.toByte(), (size shr 8).toByte(), size.toByte()))
            }
            parts.forEach(out::write)
            return out.toByteArray()
        }
    }
}
