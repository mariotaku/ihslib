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

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IHS_CRYPTO_AES_BLOCK_SIZE 16

int IHS_CryptoSymmetricEncrypt(const uint8_t *in, size_t inLen, const uint8_t *key, size_t keyLen, uint8_t *out,
                               size_t *outLen);

int IHS_CryptoSymmetricEncryptWithIV(const uint8_t *in, size_t inLen, const uint8_t *iv, size_t ivLen,
                                     const uint8_t *key, size_t keyLen, bool withIV, uint8_t *out, size_t *outLen);

int IHS_CryptoSymmetricDecrypt(const uint8_t *in, size_t inLen, const uint8_t *key, size_t keyLen, uint8_t *out,
                               size_t *outLen);

/**
 * Decrypt AES-CBC ciphertext with an explicit IV.
 * @attention \p out may alias \p in for in-place decryption. Implementations must copy each ciphertext
 * block before writing the plaintext block over it.
 */
int IHS_CryptoSymmetricDecryptWithIV(const uint8_t *in, size_t inLen, const uint8_t *iv, size_t ivLen,
                                     const uint8_t *key, size_t keyLen, uint8_t *out, size_t *outLen);

int IHS_CryptoRSAEncrypt(const uint8_t *in, size_t inLen, const uint8_t *key, size_t keyLen, uint8_t *out,
                         size_t *outLen);

uint32_t IHS_CryptoRandomUInt32();

#define IHS_CRYPTO_SHA256_SIZE 32
#define IHS_CRYPTO_X25519_KEY_SIZE 32

int IHS_CryptoRandomBytes(uint8_t *out, size_t len);

int IHS_CryptoSHA256(const uint8_t *in, size_t inLen, uint8_t out[IHS_CRYPTO_SHA256_SIZE]);

/**
 * Derive the X25519 (RFC 7748) public key of a private key made of 32 random bytes.
 */
int IHS_CryptoX25519PublicKey(const uint8_t privateKey[IHS_CRYPTO_X25519_KEY_SIZE],
                              uint8_t publicKey[IHS_CRYPTO_X25519_KEY_SIZE]);

/**
 * Steam's CCrypto::PerformKeyExchange: SHA-256 of the X25519 shared secret.
 */
int IHS_CryptoKeyExchange(const uint8_t privateKey[IHS_CRYPTO_X25519_KEY_SIZE],
                          const uint8_t peerPublicKey[IHS_CRYPTO_X25519_KEY_SIZE],
                          uint8_t secret[IHS_CRYPTO_SHA256_SIZE]);