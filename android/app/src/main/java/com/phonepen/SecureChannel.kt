package com.phonepen

import java.nio.ByteBuffer
import java.security.KeyFactory
import java.security.KeyPair
import java.security.spec.X509EncodedKeySpec
import javax.crypto.Cipher
import javax.crypto.KeyAgreement
import javax.crypto.Mac
import javax.crypto.spec.GCMParameterSpec
import javax.crypto.spec.SecretKeySpec

/** The phone's half of SecureChannel in mac/Link.swift. */
class SecureChannel(mine: KeyPair, mac: ByteArray, phoneNonce: ByteArray, macNonce: ByteArray) {
    private val sendKey: SecretKeySpec
    private val receiveKey: SecretKeySpec
    private var sent = 0L // writer thread only
    private var received = 0L // reader thread only

    init {
        require(mac.size == POINT)
        val header = mine.public.encoded.dropLast(POINT).toByteArray() // same curve, same DER header
        val macKey = KeyFactory.getInstance("EC").generatePublic(X509EncodedKeySpec(header + mac))
        val shared = KeyAgreement.getInstance("ECDH").run { init(mine.private); doPhase(macKey, true); generateSecret() }
        // HKDF-SHA256, 64 bytes
        val prk = hmac(phoneNonce + macNonce, shared)
        val info = "phonepen".toByteArray() + point(mine) + mac
        val first = hmac(prk, info + 1)
        sendKey = SecretKeySpec(first, "AES")
        receiveKey = SecretKeySpec(hmac(prk, first + info + 2), "AES")
    }

    fun seal(plain: ByteArray): ByteArray = cipher(Cipher.ENCRYPT_MODE, sendKey, sent++).doFinal(plain)
    fun open(sealed: ByteArray): ByteArray = cipher(Cipher.DECRYPT_MODE, receiveKey, received++).doFinal(sealed)

    private fun cipher(mode: Int, key: SecretKeySpec, n: Long) = Cipher.getInstance("AES/GCM/NoPadding").apply {
        init(mode, key, GCMParameterSpec(128, ByteBuffer.allocate(12).putInt(0).putLong(n).array()))
    }

    private fun hmac(key: ByteArray, data: ByteArray) =
        Mac.getInstance("HmacSHA256").run { init(SecretKeySpec(key, "HmacSHA256")); doFinal(data) }

    companion object {
        const val POINT = 65 // uncompressed P-256 public key

        fun point(k: KeyPair): ByteArray = k.public.encoded.takeLast(POINT).toByteArray()
    }
}
