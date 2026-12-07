# ML-DSA-44 verification (NIST FIPS 204)

Used by the hybrid key of O (`O_KEY_ALG_SECP256K1_MLDSA44` in `src/primitives/o_key.h`), the key an identity
provider signs its approvals with. The node only **verifies**: there is no key generation and no signing here.

The C++ entry point is `src/crypto/mldsa44.h` (`mldsa44::Verify`).

## Where the code comes from

The reference implementation of the algorithm's authors, <https://github.com/pq-crystals/dilithium>, directory `ref/`,
at commit `d35ba3fe5449bee3e6d43e1f296c3ca818bd36be` (3 June 2026), built with `DILITHIUM_MODE=2` (= ML-DSA-44).
Licence: public domain (CC0) or Apache 2.0, see `ref/LICENSE`.

- `ref/` holds the upstream files **byte for byte** (SHA-256 below). Not copied: `sign.c`, `randombytes.c`, `api.h`,
  the tests, the build files, the AVX2 version.
- `verify.c` holds the two verification functions of upstream `ref/sign.c` (`crypto_sign_verify_internal` and
  `crypto_sign_verify`, lines 274 to 396), copied without change under a new list of includes. The rest of `sign.c`
  (key generation, signing) is left out, so nothing here needs a random number source.
- Some functions of `ref/` are only used for signing (for example in `poly.c` and `packing.c`). They are compiled and
  never called; the files were kept whole so that they can be compared with upstream.

This choice of implementation has **not been reviewed by a cryptographer**. Other candidates: `mldsa-native`
(pq-code-package), PQClean, liboqs, or the ML-DSA of a TLS library. Replacing it changes no format and no rule, as
long as the replacement verifies the same signatures.

## How it is checked

- `src/test/o_key_tests.cpp`, case `mldsa44_nist_vectors`: the 15 ML-DSA-44 signature verification vectors of the
  NIST ACVP server (external interface, pure, with context), 3 that must verify and 12 that must not.
- The hybrid test cases verify signatures that were made with another implementation (OpenSSL, through the python
  `cryptography` package), see `src/test/o_mldsa44_vectors.h`.

## To compare with upstream

```
git clone https://github.com/pq-crystals/dilithium && cd dilithium && git checkout d35ba3fe5449bee3e6d43e1f296c3ca818bd36be
for f in config.h params.h fips202.c fips202.h ntt.c ntt.h packing.c packing.h poly.c poly.h polyvec.c polyvec.h \
         reduce.c reduce.h rounding.c rounding.h sign.h symmetric.h symmetric-shake.c; do
  cmp ref/$f <o-blockchain>/src/crypto/mldsa44/ref/$f
done
```

| File | SHA-256 |
|---|---|
| `ref/AUTHORS.md` | `a287eab6ddbae48cf93b5b043b7c1e775f3e78247554cfb42659602847addfae` |
| `ref/LICENSE` | `573f5a0f6eb40308667e3cefd101a3bc3d47a09c034514873bfdffe1fdeaec4a` |
| `ref/config.h` | `4f798c78a3b44669fc0febc116b9235692a555987b09d528df3e644415d4dea9` |
| `ref/fips202.c` | `e4e486d8c839805ae9ad0c2976c3ad4455eeb9a4126835cb1583d7c287ccd9f6` |
| `ref/fips202.h` | `e5e06085263e4b7726c398095fd2c6d65e8f1c714de49537198d937d9dae9bb6` |
| `ref/ntt.c` | `921b76ae7a183305893800e69c0b9ea561bffd2a6e85621767eb789c02a0f8d0` |
| `ref/ntt.h` | `32345efead2c237177f3c0e050c26caf6c9d1772a629664632d9ff32f2693a3e` |
| `ref/packing.c` | `af51fe6b63164c17a765fcca14afa1ad2bfa11a1389a1964781951cdaf0f6016` |
| `ref/packing.h` | `73b2a0840e23e53edaf9a3509120864ec7ee82b1a2329f35816642a788c96509` |
| `ref/params.h` | `1d6c116396e3d20f40d72c35a093af2be9f03177282762bdbdb282bb4c4b64af` |
| `ref/poly.c` | `845f8991d166c9facbfc9646da77e9e9f6b75f0ea8fb9d629e8ac5f234707d6d` |
| `ref/poly.h` | `2b63cc2ec62c027dd16cf92bd120a4bc4f3a41a94a4a51b2005d366fc30a0330` |
| `ref/polyvec.c` | `2fa664c380a5bef7e2e9868e0b8f02f8353c4bd81afe0d6328b498baf6864eac` |
| `ref/polyvec.h` | `6523a95d74add7e36129831fd5a72370c6275703fafd1529b6af59ef9645368e` |
| `ref/reduce.c` | `3088cac3d23355a3f9adaac9fd4ee864be9caf5fb0ad30bcb4a4da17dba0e4f4` |
| `ref/reduce.h` | `9abe0b725e0608948eaa74fabd01c4701de5480ce9494a5f6bfa35140eee0399` |
| `ref/rounding.c` | `7223dbbe56b1fba226d536d64eaf05b1ad3f249d33ec767ee655eee471478816` |
| `ref/rounding.h` | `7459644c21e7cbfe48361a1f6b6fda687ff8792f8e0577a0862b3de620558d25` |
| `ref/sign.h` | `a22ea01f54c68888d75db42def615aa7ca6050679894aab3a048904d98830210` |
| `ref/symmetric-shake.c` | `5b23002163d0dd4a1030e51fed8994a06972644e923df0feca6d1d183f4bdd45` |
| `ref/symmetric.h` | `a272fe9473a968936121a1aa52ac928790bb653b3697fe58ffd3935f08aaaa14` |
