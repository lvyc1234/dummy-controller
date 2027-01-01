#include "identity.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "lwip/sockets.h"
#include "mbedtls/oid.h"
#include "mbedtls/pem.h"
#include "mbedtls/pk.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

#if !defined(MBEDTLS_X509_CRT_WRITE_C) || !defined(MBEDTLS_PEM_WRITE_C)
#error "Enable X.509 certificate and PEM writing in sdkconfig"
#endif

enum { DER_CAP = 1024, CERT_CAP = 1536, KEY_CAP = 256 };

// Only the 32-byte private scalar is persistent. Never replace an existing
// record on a read, length or import error: that would break device pairing.
static esp_err_t device_key(nvs_handle_t settings, mbedtls_pk_context *key)
{
    static const char name[] = "tls_p256_v3";
    uint8_t raw[32] = {0};
    size_t len = sizeof(raw);
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    mbedtls_svc_key_id_t id = MBEDTLS_SVC_KEY_ID_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_EXPORT | PSA_KEY_USAGE_SIGN_HASH);
    psa_set_key_algorithm(&attr, MBEDTLS_PK_ALG_ECDSA(PSA_ALG_SHA_256));

    esp_err_t err = nvs_get_blob(settings, name, raw, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_FAIL;
        if (psa_generate_key(&attr, &id) != PSA_SUCCESS ||
            psa_export_key(id, raw, sizeof(raw), &len) != PSA_SUCCESS ||
            len != sizeof(raw)) goto done;
        err = nvs_set_blob(settings, name, raw, len);
        if (err == ESP_OK) err = nvs_commit(settings);
    } else if (err == ESP_OK) {
        if (len != sizeof(raw)) err = ESP_ERR_INVALID_SIZE;
        else if (psa_import_key(&attr, raw, len, &id) != PSA_SUCCESS) err = ESP_FAIL;
    }
    if (err == ESP_OK && mbedtls_pk_copy_from_psa(id, key) != 0) err = ESP_FAIL;
done:
    mbedtls_platform_zeroize(raw, sizeof(raw));
    psa_reset_key_attributes(&attr);
    psa_destroy_key(id);
    return err;
}

static bool sha256(const uint8_t *data, size_t len, uint8_t result[32])
{
    size_t n;
    return psa_hash_compute(PSA_ALG_SHA_256, data, len, result, 32, &n) == PSA_SUCCESS && n == 32;
}

static bool fingerprint(const uint8_t *der, size_t len, char hex[65])
{
    static const char digits[] = "0123456789abcdef";
    uint8_t digest[32];
    if (!sha256(der, len, digest)) return false;
    for (size_t i = 0; i < sizeof(digest); ++i) {
        hex[i * 2] = digits[digest[i] >> 4];
        hex[i * 2 + 1] = digits[digest[i] & 15];
    }
    hex[64] = '\0';
    return true;
}

static void add_san(mbedtls_x509_san_list *names, size_t *count, int type,
                    const void *bytes, size_t len)
{
    mbedtls_x509_san_list *entry = &names[*count];
    if (*count) names[*count - 1].next = entry;
    entry->node.type = type;
    entry->node.san.unstructured_name.p = (unsigned char *)bytes;
    entry->node.san.unstructured_name.len = len;
    ++*count;
}

// DNS names are validated by the network profile parser. Encode each IP
// SAN as exactly 4 or 16 network-order bytes, never as a DNS string.
static bool set_names(mbedtls_x509write_cert *crt, const arm_addrs_t *a,
                      const char spki[65], uint8_t scratch[DER_CAP])
{
    mbedtls_x509_san_list names[ARM_V6_MAX + 3] = {0};
    struct in_addr v4;
    struct in6_addr v6[ARM_V6_MAX];
    size_t n = 0;
    add_san(names, &n, MBEDTLS_X509_SAN_DNS_NAME, a->factory_mdns, strlen(a->factory_mdns));
    if (a->domain[0] && strcmp(a->factory_mdns, a->domain))
        add_san(names, &n, MBEDTLS_X509_SAN_DNS_NAME, a->domain, strlen(a->domain));
    if (a->ip4[0]) {
        if (inet_pton(AF_INET, a->ip4, &v4) != 1) return false;
        add_san(names, &n, MBEDTLS_X509_SAN_IP_ADDRESS, &v4, 4);
    }
    for (size_t i = 0; i < a->n6; ++i) {
        if (inet_pton(AF_INET6, a->ip6[i], &v6[i]) != 1) return false;
        add_san(names, &n, MBEDTLS_X509_SAN_IP_ADDRESS, &v6[i], 16);
    }

    // A stable serial plus deterministic ECDSA preserves the leaf fingerprint
    // on a reboot with unchanged SANs. Bump the profile byte when changing
    // certificate attributes. No NVS write is needed on address changes.
    uint8_t serial[32];
    scratch[0] = 1;
    memcpy(scratch + 1, spki, 64);
    size_t used = 65;
    for (size_t i = 0; i < n; ++i) {
        const mbedtls_x509_buf *value = &names[i].node.san.unstructured_name;
        if (value->len > 255 || used + 2 + value->len > DER_CAP) return false;
        scratch[used++] = (uint8_t)names[i].node.type;
        scratch[used++] = (uint8_t)value->len;
        memcpy(scratch + used, value->p, value->len);
        used += value->len;
    }
    if (!sha256(scratch, used, serial)) return false;
    serial[0] = (serial[0] & 0x7f) | 1;
    return mbedtls_x509write_crt_set_serial_raw(crt, serial, 16) == 0 &&
           mbedtls_x509write_crt_set_subject_alternative_name(crt, names) == 0;
}

static bool sign_cert(mbedtls_pk_context *key, mbedtls_x509write_cert *crt,
                      const arm_addrs_t *a, uint8_t *der, uint8_t *pem, arm_identity_t *out)
{
    char subject[sizeof(a->factory_mdns) + 3];
    snprintf(subject, sizeof(subject), "CN=%s", a->factory_mdns);
    mbedtls_asn1_sequence usage = {
        .buf = {.tag = MBEDTLS_ASN1_OID, .p = (unsigned char *)MBEDTLS_OID_SERVER_AUTH,
                .len = MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH)}
    };
    int n = mbedtls_pk_write_pubkey_der(key, der, DER_CAP);
    if (n < 1 || !fingerprint(der + DER_CAP - n, n, out->spki)) return false;

    mbedtls_x509write_crt_set_version(crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_subject_key(crt, key);
    mbedtls_x509write_crt_set_issuer_key(crt, key);
    mbedtls_x509write_crt_set_md_alg(crt, MBEDTLS_MD_SHA256);
    // Network access and an accurate RTC are not prerequisites for LAN use.
    if (mbedtls_x509write_crt_set_subject_name(crt, subject) ||
        mbedtls_x509write_crt_set_issuer_name(crt, subject) ||
        mbedtls_x509write_crt_set_validity(crt, "20250101000000", "20491231235959") ||
        mbedtls_x509write_crt_set_basic_constraints(crt, 0, -1) ||
        mbedtls_x509write_crt_set_key_usage(crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE) ||
        mbedtls_x509write_crt_set_ext_key_usage(crt, &usage) ||
        !set_names(crt, a, out->spki, der)) return false;

    n = mbedtls_x509write_crt_der(crt, der, DER_CAP);
    if (n < 1 || !fingerprint(der + DER_CAP - n, n, out->fingerprint)) return false;
    return mbedtls_pem_write_buffer("-----BEGIN CERTIFICATE-----\n",
                                    "-----END CERTIFICATE-----\n", der + DER_CAP - n, n,
                                    pem, CERT_CAP, &out->cert_len) == 0;
}

void identity_free(arm_identity_t *out)
{
    if (!out) return;
    if (out->key) mbedtls_platform_zeroize((void *)out->key, KEY_CAP);
    free((void *)out->key);
    free((void *)out->cert);
    *out = (arm_identity_t){0};
}

esp_err_t identity_create(nvs_handle_t settings, const arm_addrs_t *a, arm_identity_t *out)
{
    if (!a || !out || !a->factory_mdns[0] || !a->mdns[0] || a->n6 > ARM_V6_MAX) return ESP_ERR_INVALID_ARG;
    mbedtls_pk_context key;
    mbedtls_x509write_cert crt;
    mbedtls_pk_init(&key);
    mbedtls_x509write_crt_init(&crt);

    uint8_t *key_pem = calloc(1, KEY_CAP);
    uint8_t *cert_pem = malloc(CERT_CAP);
    uint8_t *der = malloc(DER_CAP);
    *out = (arm_identity_t){.key = key_pem, .cert = cert_pem};
    esp_err_t err = ESP_ERR_NO_MEM;
    if (!key_pem || !cert_pem || !der) goto done;
    err = device_key(settings, &key);
    if (err != ESP_OK) goto done;
    if (mbedtls_pk_write_key_pem(&key, key_pem, KEY_CAP) ||
        !sign_cert(&key, &crt, a, der, cert_pem, out)) {
        err = ESP_FAIL;
        goto done;
    }
    out->key_len = strlen((const char *)key_pem) + 1;
done:
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&key);
    free(der);
    if (err != ESP_OK) identity_free(out);
    return err;
}
