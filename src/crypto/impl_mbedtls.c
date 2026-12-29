/*
 *  _____  _   _  _____  _  _  _
 * |_   _|| | | |/  ___|| |(_)| |     Steam
 *   | |  | |_| |\ `--. | | _ | |__     In-Home
 *   | |  |  _  | `--. \| || || '_ \      Streaming
 *  _| |_ | | | |/\__/ /| || || |_) |       Library
 *  \___/ \_| |_/\____/ |_||_||_.__/
 *
 * Copyright (c) 2022 Mariotaku <https://github.com/mariotaku>.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "crypto.h"
#include "endianness.h"

#include <string.h>
#include <stdlib.h>
#include <assert.h>

#include <mbedtls/pk.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ecp.h>
#include <mbedtls/sha256.h>
#include <mbedtls/platform_util.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))

static bool CheckPKCS7Pad(const uint8_t *data, uint8_t pad);

static int CryptoAES_CBC_PKCS7Pad(const uint8_t *in, size_t inLen, const uint8_t iv[16],
                                  const uint8_t *key, size_t keyLen, uint8_t *out, size_t *outLen, bool enc);

static int CryptoAES_ECB(const uint8_t *in, const uint8_t *key, size_t keyLen, uint8_t *out, bool enc);


int IHS_CryptoSymmetricEncrypt(const uint8_t *in, size_t inLen, const uint8_t *key, size_t keyLen, uint8_t *out,
                               size_t *outLen) {
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_ctr_drbg_init(&ctr_drbg);
    mbedtls_entropy_context entropy;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy,
                          (const unsigned char *) "@IHSlib@", 8);
    uint8_t iv[16];
    mbedtls_ctr_drbg_random(&ctr_drbg, iv, 16);
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_entropy_free(&entropy);
    return IHS_CryptoSymmetricEncryptWithIV(in, inLen, iv, 16, key, keyLen, true, out, outLen);
}

int IHS_CryptoSymmetricEncryptWithIV(const uint8_t *in, size_t inLen, const uint8_t *iv, size_t ivLen,
                                     const uint8_t *key, size_t keyLen, bool withIV, uint8_t *out, size_t *outLen) {

    size_t offset = 0;
    int ret;
    if (withIV) {
        uint8_t *ivEnc = malloc(ivLen);
        if ((ret = CryptoAES_ECB(iv, key, keyLen, ivEnc, true)) != 0) {
            free(ivEnc);
            return ret;
        }
        memcpy(out + offset, ivEnc, ivLen);
        free(ivEnc);
        offset += ivLen;
    }
    size_t cipherLen = *outLen - offset;
    if ((ret = CryptoAES_CBC_PKCS7Pad(in, inLen, iv, key, keyLen, out + offset, &cipherLen, true)) != 0) {
        return ret;
    }
    offset += cipherLen;
    *outLen = offset;
    return ret;
}

int IHS_CryptoSymmetricDecrypt(const uint8_t *in, size_t inLen, const uint8_t *key, size_t keyLen, uint8_t *out,
                               size_t *outLen) {
    // Need at least one block for the embedded IV plus one block of ciphertext. A short
    // input would underflow `inLen - 16` to ~SIZE_MAX and walk far past `in`.
    if (inLen < 2 * IHS_CRYPTO_AES_BLOCK_SIZE) return -1;
    uint8_t iv[16];
    int ret = CryptoAES_ECB(in, key, keyLen, iv, false);
    if (ret != 0) return ret;
    return IHS_CryptoSymmetricDecryptWithIV(&in[16], inLen - 16, iv, 16, key, keyLen, out, outLen);
}

int IHS_CryptoSymmetricDecryptWithIV(const uint8_t *in, size_t inLen, const uint8_t *iv, size_t ivLen,
                                     const uint8_t *key, size_t keyLen, uint8_t *out, size_t *outLen) {
    assert(ivLen == 16);
    // CBC requires a non-empty ciphertext that is a multiple of the block size.
    // CryptoAES_CBC_PKCS7Pad checks the multiple-of-block constraint but would still
    // read out[-1] for PKCS7-pad extraction if inLen were 0.
    if (inLen == 0) return -1;
    return CryptoAES_CBC_PKCS7Pad(in, inLen, iv, key, keyLen, out, outLen, false);
}


int IHS_CryptoRSAEncrypt(const uint8_t *in, size_t inLen, const uint8_t *key, size_t keyLen, uint8_t *out,
                         size_t *outLen) {
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_ctr_drbg_init(&ctr_drbg);
    mbedtls_entropy_context entropy;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy,
                          (const unsigned char *) "@IHSlib@", 8);

    int ret;
    if ((ret = mbedtls_pk_parse_public_key(&pk, key, keyLen)) != 0) {
        goto exit;
    }
    mbedtls_rsa_context *rsa = mbedtls_pk_rsa(pk);
    if ((ret = mbedtls_rsa_check_pubkey(rsa)) != 0) {
        goto exit;
    }
    if (*outLen < mbedtls_rsa_get_len(rsa)) {
        ret = MBEDTLS_ERR_RSA_OUTPUT_TOO_LARGE;
        goto exit;
    }

    mbedtls_rsa_set_padding(rsa, MBEDTLS_RSA_PKCS_V21, MBEDTLS_MD_SHA1);

#if MBEDTLS_VERSION_NUMBER >= 0x03000000
    ret = mbedtls_rsa_rsaes_oaep_encrypt(rsa, mbedtls_ctr_drbg_random, &ctr_drbg, NULL, 0, inLen,
                                         in, out);
#else
    ret = mbedtls_rsa_rsaes_oaep_encrypt(rsa, mbedtls_ctr_drbg_random, &ctr_drbg, MBEDTLS_RSA_PUBLIC, NULL, 0, inLen,
                                         in, out);
#endif
    if (ret == 0) {
        *outLen = mbedtls_rsa_get_len(rsa);
    }
    exit:
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_entropy_free(&entropy);
    mbedtls_pk_free(&pk);
    return ret;
}

static int CryptoAES_CBC_PKCS7Pad(const uint8_t *in, size_t inLen, const uint8_t iv[16], const uint8_t *key,
                                  size_t keyLen, uint8_t *out, size_t *outLen, bool enc) {
    int ret = 0;
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    uint8_t block[IHS_CRYPTO_AES_BLOCK_SIZE], blockIv[IHS_CRYPTO_AES_BLOCK_SIZE];
    memcpy(blockIv, iv, IHS_CRYPTO_AES_BLOCK_SIZE);
    if (enc) {
        size_t blockCount = (inLen / IHS_CRYPTO_AES_BLOCK_SIZE + 1), writeLen = blockCount * IHS_CRYPTO_AES_BLOCK_SIZE;
        if (*outLen < writeLen) {
            ret = -1;
            goto cleanup;
        }
        mbedtls_aes_setkey_enc(&aes, key, keyLen * 8);
        for (size_t i = 0; i < writeLen; i += IHS_CRYPTO_AES_BLOCK_SIZE) {
            size_t inCopyLen = MIN(inLen - i, IHS_CRYPTO_AES_BLOCK_SIZE);
            if (inCopyLen > 0) {
                memcpy(block, in + i, inCopyLen);
            }
            if (inCopyLen < IHS_CRYPTO_AES_BLOCK_SIZE) {
                /* Perform PKCS7 padding */
                memset(&block[inCopyLen], (uint8_t) (IHS_CRYPTO_AES_BLOCK_SIZE - inCopyLen),
                       IHS_CRYPTO_AES_BLOCK_SIZE - inCopyLen);
            }
            ret = mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_ENCRYPT, IHS_CRYPTO_AES_BLOCK_SIZE, blockIv, block, &out[i]);
            if (ret != 0) break;
        }
        if (ret == 0) {
            *outLen = writeLen;
        }
    } else {
        if (*outLen < inLen || (inLen % IHS_CRYPTO_AES_BLOCK_SIZE) != 0) {
            ret = -1;
            goto cleanup;
        }
        mbedtls_aes_setkey_dec(&aes, key, keyLen * 8);
        for (size_t i = 0; i < inLen; i += IHS_CRYPTO_AES_BLOCK_SIZE) {
            // Copying into `block` first is what makes `out == in` safe: mbedtls chains the IV from the
            // ciphertext block it is handed, so it must not be the buffer we are overwriting.
            memcpy(block, in + i, IHS_CRYPTO_AES_BLOCK_SIZE);
            ret = mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_DECRYPT, IHS_CRYPTO_AES_BLOCK_SIZE, blockIv, block, &out[i]);
            if (ret != 0) {
                goto cleanup;
            }
        }
        /* Remove PKCS7 padding */
        uint8_t padLen = out[inLen - 1];
        if (padLen > IHS_CRYPTO_AES_BLOCK_SIZE) {
            ret = -1;
            goto cleanup;
        }
        if (!CheckPKCS7Pad(&out[inLen - padLen], padLen)) {
            ret = -1;
            goto cleanup;
        }
        *outLen = inLen - padLen;
    }
    cleanup:
    mbedtls_aes_free(&aes);
    return ret;
}

static int CryptoAES_ECB(const uint8_t *in, const uint8_t *key, size_t keyLen, uint8_t *out, bool enc) {
    int ret;
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    if (enc) {
        mbedtls_aes_setkey_enc(&aes, key, keyLen * 8);
    } else {
        mbedtls_aes_setkey_dec(&aes, key, keyLen * 8);
    }
    ret = mbedtls_aes_crypt_ecb(&aes, enc ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, in, out);
    mbedtls_aes_free(&aes);
    return ret;
}

static bool CheckPKCS7Pad(const uint8_t *data, uint8_t pad) {
    for (int i = 0; i < pad; i++) {
        if (data[i] != pad) {
            return false;
        }
    }
    return true;
}

uint32_t IHS_CryptoRandomUInt32() {
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_ctr_drbg_init(&ctr_drbg);
    mbedtls_entropy_context entropy;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy,
                          (const unsigned char *) "@IHSlib@", 8);
    uint8_t out[4];
    mbedtls_ctr_drbg_random(&ctr_drbg, out, 4);
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_entropy_free(&entropy);

    uint32_t ret;
    IHS_ReadUInt32LE(out, &ret);
    return ret;
}

int IHS_CryptoRandomBytes(uint8_t *out, size_t len) {
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_ctr_drbg_init(&ctr_drbg);
    mbedtls_entropy_context entropy;
    mbedtls_entropy_init(&entropy);
    int ret = mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy,
                                    (const unsigned char *) "@IHSlib@", 8);
    if (ret == 0) {
        ret = mbedtls_ctr_drbg_random(&ctr_drbg, out, len);
    }
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_entropy_free(&entropy);
    return ret;
}

int IHS_CryptoSHA256(const uint8_t *in, size_t inLen, uint8_t out[IHS_CRYPTO_SHA256_SIZE]) {
#if MBEDTLS_VERSION_NUMBER >= 0x03000000
    return mbedtls_sha256(in, inLen, out, 0);
#else
    return mbedtls_sha256_ret(in, inLen, out, 0);
#endif
}

/**
 * X25519 through mbedTLS' ECP module, which uses little endian X-only coordinates for Montgomery curves just like
 * RFC 7748. peerPublicKey == NULL multiplies the base point, i.e. derives the public key.
 */
static int CryptoX25519(const uint8_t privateKey[IHS_CRYPTO_X25519_KEY_SIZE],
                        const uint8_t peerPublicKey[IHS_CRYPTO_X25519_KEY_SIZE],
                        uint8_t out[IHS_CRYPTO_X25519_KEY_SIZE]) {
    mbedtls_ecp_group grp;
    mbedtls_mpi d;
    mbedtls_ecp_point peer, result;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_entropy_context entropy;
    mbedtls_ecp_group_init(&grp);
    mbedtls_mpi_init(&d);
    mbedtls_ecp_point_init(&peer);
    mbedtls_ecp_point_init(&result);
    mbedtls_ctr_drbg_init(&ctr_drbg);
    mbedtls_entropy_init(&entropy);

    uint8_t scalar[IHS_CRYPTO_X25519_KEY_SIZE];
    memcpy(scalar, privateKey, sizeof(scalar));
    scalar[0] &= 248;
    scalar[31] &= 127;
    scalar[31] |= 64;

    int ret;
    size_t len = 0;
    if ((ret = mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy,
                                     (const unsigned char *) "@IHSlib@", 8)) != 0) {
        goto exit;
    }
    if ((ret = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_CURVE25519)) != 0) {
        goto exit;
    }
    if ((ret = mbedtls_mpi_read_binary_le(&d, scalar, sizeof(scalar))) != 0) {
        goto exit;
    }
    if (peerPublicKey != NULL &&
        (ret = mbedtls_ecp_point_read_binary(&grp, &peer, peerPublicKey, IHS_CRYPTO_X25519_KEY_SIZE)) != 0) {
        goto exit;
    }
    if ((ret = mbedtls_ecp_mul(&grp, &result, &d, peerPublicKey != NULL ? &peer : &grp.G,
                               mbedtls_ctr_drbg_random, &ctr_drbg)) != 0) {
        goto exit;
    }
    if ((ret = mbedtls_ecp_point_write_binary(&grp, &result, MBEDTLS_ECP_PF_UNCOMPRESSED, &len, out,
                                              IHS_CRYPTO_X25519_KEY_SIZE)) != 0) {
        goto exit;
    }
    // A low order peer key yields all zeros, reject it like RFC 7748 suggests.
    uint8_t acc = 0;
    for (size_t i = 0; i < IHS_CRYPTO_X25519_KEY_SIZE; i++) {
        acc |= out[i];
    }
    if (len != IHS_CRYPTO_X25519_KEY_SIZE || acc == 0) {
        ret = MBEDTLS_ERR_ECP_INVALID_KEY;
    }
    exit:
    mbedtls_platform_zeroize(scalar, sizeof(scalar));
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_entropy_free(&entropy);
    mbedtls_ecp_point_free(&result);
    mbedtls_ecp_point_free(&peer);
    mbedtls_mpi_free(&d);
    mbedtls_ecp_group_free(&grp);
    return ret;
}

int IHS_CryptoX25519PublicKey(const uint8_t privateKey[IHS_CRYPTO_X25519_KEY_SIZE],
                              uint8_t publicKey[IHS_CRYPTO_X25519_KEY_SIZE]) {
    return CryptoX25519(privateKey, NULL, publicKey);
}

int IHS_CryptoKeyExchange(const uint8_t privateKey[IHS_CRYPTO_X25519_KEY_SIZE],
                          const uint8_t peerPublicKey[IHS_CRYPTO_X25519_KEY_SIZE],
                          uint8_t secret[IHS_CRYPTO_SHA256_SIZE]) {
    uint8_t shared[IHS_CRYPTO_X25519_KEY_SIZE];
    int ret = CryptoX25519(privateKey, peerPublicKey, shared);
    if (ret == 0) {
        ret = IHS_CryptoSHA256(shared, sizeof(shared), secret);
    }
    mbedtls_platform_zeroize(shared, sizeof(shared));
    return ret;
}
