/*
 * PROJECT:     LiberNT Kernel-Mode Test Suite
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Validate the kernel BCrypt primitive surface with known answers
 * COPYRIGHT:   Copyright 2026 Ahmed Arif
 */

#include <kmt_test.h>
#include <bcrypt.h>

#define TEST_TAG 'tCbK'

static const WCHAR AesCmacAlgorithm[] = L"AES-CMAC";
static const WCHAR Sp800108Algorithm[] = L"SP800_108_CTR_HMAC";

static const UCHAR Sha256Abc[] =
{
    0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
    0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
    0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
    0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad
};

static const UCHAR HmacSha256QuickFox[] =
{
    0xf7, 0xbc, 0x83, 0xf4, 0x30, 0x53, 0x84, 0x24,
    0xb1, 0x32, 0x98, 0xe6, 0xaa, 0x6f, 0xb1, 0x43,
    0xef, 0x4d, 0x59, 0xa1, 0x49, 0x46, 0x17, 0x59,
    0x97, 0x47, 0x9d, 0xbc, 0x2d, 0x1a, 0x3c, 0xd8
};

static const UCHAR AesCmacEmpty[] =
{
    0xbb, 0x1d, 0x69, 0x29, 0xe9, 0x59, 0x37, 0x28,
    0x7f, 0xa3, 0x7d, 0x12, 0x9b, 0x75, 0x67, 0x46
};

static const UCHAR Pbkdf2Sha256OneIteration[] =
{
    0x12, 0x0f, 0xb6, 0xcf, 0xfc, 0xf8, 0xb3, 0x2c,
    0x43, 0xe7, 0x22, 0x52, 0x56, 0xc4, 0xf8, 0x37,
    0xa8, 0x65, 0x48, 0xc9, 0x2c, 0xcc, 0x35, 0x48,
    0x08, 0x05, 0x98, 0x7c, 0xb7, 0x0b, 0xe1, 0x7b
};

static const UCHAR Sp800108HmacSha256[] =
{
    0x3d, 0xb7, 0x7b, 0x1c, 0x21, 0x6e, 0x64, 0x41,
    0xc3, 0x01, 0xee, 0xf7, 0x0b, 0x5e, 0x39, 0x47,
    0xb8, 0x31, 0x83, 0x16, 0xd4, 0xa8, 0x2a, 0x7e,
    0x78, 0xbb, 0x56, 0xb8, 0xd2, 0xa3, 0x41, 0x8b
};

static VOID
CheckBytes(
    _In_ PCSTR Name,
    _In_reads_bytes_(Size) const UCHAR *Actual,
    _In_reads_bytes_(Size) const UCHAR *Expected,
    _In_ SIZE_T Size)
{
    ok(RtlCompareMemory(Actual, Expected, Size) == Size,
       "%s known-answer mismatch\n", Name);
}

static VOID
TestSha256(VOID)
{
    static const UCHAR Input[] = {'a', 'b', 'c'};
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_HASH_HANDLE Hash = NULL;
    PUCHAR Object = NULL;
    UCHAR Output[sizeof(Sha256Abc)];
    ULONG ObjectSize = 0, ResultSize = 0;
    NTSTATUS Status;

    Status = BCryptOpenAlgorithmProvider(&Algorithm,
                                         BCRYPT_SHA256_ALGORITHM,
                                         NULL,
                                         BCRYPT_HASH_REUSABLE_FLAG);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    Status = BCryptGetProperty(Algorithm, BCRYPT_OBJECT_LENGTH,
                               (PUCHAR)&ObjectSize, sizeof(ObjectSize),
                               &ResultSize, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_ulong(ResultSize, sizeof(ObjectSize));
    ok(ObjectSize != 0, "zero hash object size\n");
    Object = ExAllocatePoolWithTag(NonPagedPoolNx, ObjectSize, TEST_TAG);
    ok(Object != NULL, "hash object allocation failed\n");
    if (Object == NULL)
        goto Cleanup;

    Status = BCryptCreateHash(Algorithm, &Hash, Object, ObjectSize,
                              NULL, 0, BCRYPT_HASH_REUSABLE_FLAG);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    Status = BCryptHashData(Hash, (PUCHAR)Input, sizeof(Input), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = BCryptFinishHash(Hash, Output, sizeof(Output), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    CheckBytes("SHA-256", Output, Sha256Abc, sizeof(Output));

    Status = BCryptHashData(Hash, (PUCHAR)Input, sizeof(Input), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = BCryptFinishHash(Hash, Output, sizeof(Output), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    CheckBytes("reusable SHA-256", Output, Sha256Abc, sizeof(Output));

Cleanup:
    if (Hash != NULL)
    {
        Status = BCryptDestroyHash(Hash);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }
    if (Object != NULL)
        ExFreePoolWithTag(Object, TEST_TAG);
    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

static VOID
TestHmacSha256(VOID)
{
    static const UCHAR Key[] = {'k', 'e', 'y'};
    static const UCHAR Input[] = "The quick brown fox jumps over the lazy dog";
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_HASH_HANDLE Hash = NULL;
    UCHAR Output[sizeof(HmacSha256QuickFox)];
    NTSTATUS Status;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_SHA256_ALGORITHM,
                                         NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = BCryptCreateHash(Algorithm, &Hash, NULL, 0,
                              (PUCHAR)Key, sizeof(Key), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = BCryptHashData(Hash, (PUCHAR)Input, sizeof(Input) - 1, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        Status = BCryptFinishHash(Hash, Output, sizeof(Output), 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        CheckBytes("HMAC-SHA-256", Output, HmacSha256QuickFox, sizeof(Output));
        Status = BCryptDestroyHash(Hash);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }
    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

static VOID
TestAesCmac(VOID)
{
    static const UCHAR Key[] =
    {
        0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
        0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c
    };
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_HASH_HANDLE Hash = NULL;
    UCHAR Output[sizeof(AesCmacEmpty)];
    NTSTATUS Status;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, AesCmacAlgorithm, NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = BCryptCreateHash(Algorithm, &Hash, NULL, 0,
                              (PUCHAR)Key, sizeof(Key), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = BCryptHashData(Hash, NULL, 0, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        Status = BCryptFinishHash(Hash, Output, sizeof(Output), 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        CheckBytes("AES-CMAC", Output, AesCmacEmpty, sizeof(Output));
        Status = BCryptDestroyHash(Hash);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }
    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

static VOID
TestAesCbcDecrypt(VOID)
{
    static const UCHAR KeyBytes[] =
    {
        0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
        0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c
    };
    static const UCHAR InitialVector[] =
    {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f
    };
    static const UCHAR CipherText[] =
    {
        0x76, 0x49, 0xab, 0xac, 0x81, 0x19, 0xb2, 0x46,
        0xce, 0xe9, 0x8e, 0x9b, 0x12, 0xe9, 0x19, 0x7d
    };
    static const UCHAR PlainText[] =
    {
        0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
        0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a
    };
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_KEY_HANDLE Key = NULL;
    UCHAR Iv[sizeof(InitialVector)], Output[sizeof(PlainText)];
    ULONG ResultSize = 0;
    NTSTATUS Status;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_AES_ALGORITHM, NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = BCryptSetProperty(Algorithm, BCRYPT_CHAINING_MODE,
                               (PUCHAR)BCRYPT_CHAIN_MODE_CBC,
                               sizeof(BCRYPT_CHAIN_MODE_CBC), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = BCryptGenerateSymmetricKey(Algorithm, &Key, NULL, 0,
                                        (PUCHAR)KeyBytes, sizeof(KeyBytes), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        RtlCopyMemory(Iv, InitialVector, sizeof(Iv));
        Status = BCryptDecrypt(Key, (PUCHAR)CipherText, sizeof(CipherText),
                               NULL, Iv, sizeof(Iv), Output, sizeof(Output),
                               &ResultSize, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok_eq_ulong(ResultSize, sizeof(Output));
        CheckBytes("AES-CBC decrypt", Output, PlainText, sizeof(Output));
        Status = BCryptDestroyKey(Key);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }
    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

static VOID
TestKdf(
    _In_ PCWSTR AlgorithmName,
    _In_ BOOLEAN Sp800)
{
    static const UCHAR Password[] = "password";
    static const UCHAR Salt[] = "salt";
    static const UCHAR Sp800Key[20] =
    {
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
        0x0b, 0x0b, 0x0b, 0x0b
    };
    static const UCHAR Label[] = "label";
    static const UCHAR Context[] = "context";
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_KEY_HANDLE Key = NULL;
    BCryptBuffer Buffers[3];
    BCryptBufferDesc Description;
    UCHAR Output[32];
    UINT64 Iterations = 1;
    ULONG ResultSize = 0;
    NTSTATUS Status;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, AlgorithmName, NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = BCryptGenerateSymmetricKey(Algorithm, &Key, NULL, 0,
                                        (PUCHAR)(Sp800 ? Sp800Key : Password),
                                        Sp800 ? sizeof(Sp800Key) : sizeof(Password) - 1,
                                        0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    Buffers[0].BufferType = KDF_HASH_ALGORITHM;
    Buffers[0].pvBuffer = (PVOID)BCRYPT_SHA256_ALGORITHM;
    Buffers[0].cbBuffer = sizeof(BCRYPT_SHA256_ALGORITHM);
    if (Sp800)
    {
        Buffers[1].BufferType = KDF_LABEL;
        Buffers[1].pvBuffer = (PVOID)Label;
        Buffers[1].cbBuffer = sizeof(Label) - 1;
        Buffers[2].BufferType = KDF_CONTEXT;
        Buffers[2].pvBuffer = (PVOID)Context;
        Buffers[2].cbBuffer = sizeof(Context) - 1;
    }
    else
    {
        Buffers[1].BufferType = KDF_SALT;
        Buffers[1].pvBuffer = (PVOID)Salt;
        Buffers[1].cbBuffer = sizeof(Salt) - 1;
        Buffers[2].BufferType = KDF_ITERATION_COUNT;
        Buffers[2].pvBuffer = &Iterations;
        Buffers[2].cbBuffer = sizeof(Iterations);
    }
    Description.ulVersion = BCRYPTBUFFER_VERSION;
    Description.cBuffers = RTL_NUMBER_OF(Buffers);
    Description.pBuffers = Buffers;

    Status = BCryptKeyDerivation(Key, &Description, Output, sizeof(Output),
                                 &ResultSize, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_ulong(ResultSize, sizeof(Output));
    if (NT_SUCCESS(Status))
        CheckBytes(Sp800 ? "SP800-108-HMAC-SHA-256" : "PBKDF2-HMAC-SHA-256",
                   Output,
                   Sp800 ? Sp800108HmacSha256 : Pbkdf2Sha256OneIteration,
                   sizeof(Output));
    Status = BCryptDestroyKey(Key);
    ok_eq_hex(Status, STATUS_SUCCESS);

Cleanup:
    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

static VOID
TestRandom(VOID)
{
    UCHAR First[32] = {0}, Second[32] = {0};
    UCHAR Zero[32] = {0};
    NTSTATUS Status;

    Status = BCryptGenRandom(NULL, First, sizeof(First), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = BCryptGenRandom(NULL, Second, sizeof(Second), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok(RtlCompareMemory(First, Zero, sizeof(First)) != sizeof(First),
       "RNG returned all zeroes\n");
    ok(RtlCompareMemory(First, Second, sizeof(First)) != sizeof(First),
       "two RNG calls returned identical output\n");
}

static VOID
TestRandomAtDispatch(VOID)
{
    UCHAR Buffer[32], Filler[32];
    NTSTATUS Status;
    KIRQL OldIrql;

    RtlFillMemory(Buffer, sizeof(Buffer), 0xCC);
    RtlFillMemory(Filler, sizeof(Filler), 0xCC);
    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
    Status = BCryptGenRandom(NULL, Buffer, sizeof(Buffer), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    KeLowerIrql(OldIrql);
    ok_eq_hex(Status, STATUS_NOT_SUPPORTED);
    ok(RtlCompareMemory(Buffer, Filler, sizeof(Buffer)) == sizeof(Buffer), "BCryptGenRandom at DISPATCH_LEVEL wrote the buffer\n");
}

static VOID
TestDispatchProvider(VOID)
{
    BCRYPT_ALG_HANDLE Algorithm = NULL, Paged = NULL;
    UCHAR Buffer[32], Filler[32];
    NTSTATUS Status;
    KIRQL OldIrql;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_RNG_ALGORITHM, NULL, BCRYPT_PROV_DISPATCH);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    RtlFillMemory(Buffer, sizeof(Buffer), 0xCC);
    RtlFillMemory(Filler, sizeof(Filler), 0xCC);
    Status = BCryptGenRandom(Algorithm, Buffer, sizeof(Buffer), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok(RtlCompareMemory(Buffer, Filler, sizeof(Buffer)) != sizeof(Buffer), "BCryptGenRandom left the buffer untouched\n");

    RtlFillMemory(Buffer, sizeof(Buffer), 0xCC);
    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
    Status = BCryptGenRandom(Algorithm, Buffer, sizeof(Buffer), 0);
    KeLowerIrql(OldIrql);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok(RtlCompareMemory(Buffer, Filler, sizeof(Buffer)) != sizeof(Buffer), "BCryptGenRandom at DISPATCH_LEVEL left the buffer untouched\n");

    Status = BCryptOpenAlgorithmProvider(&Paged, BCRYPT_RNG_ALGORITHM, NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        RtlFillMemory(Buffer, sizeof(Buffer), 0xCC);
        KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
        Status = BCryptGenRandom(Paged, Buffer, sizeof(Buffer), 0);
        KeLowerIrql(OldIrql);
        ok_eq_hex(Status, STATUS_INVALID_HANDLE);
        ok(RtlCompareMemory(Buffer, Filler, sizeof(Buffer)) == sizeof(Buffer), "BCryptGenRandom at DISPATCH_LEVEL wrote the buffer\n");
        Status = BCryptCloseAlgorithmProvider(Paged, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }

    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);

    Algorithm = NULL;
    Status = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_PROV_DISPATCH);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }
}

int __cdecl SystemPrng(PUCHAR RandomData, SIZE_T RandomDataLength);

static VOID
TestSystemPrng(VOID)
{
    UCHAR First[33], Second[32], Filler[32];
    KIRQL OldIrql;

    RtlFillMemory(First, sizeof(First), 0xCC);
    RtlFillMemory(Filler, sizeof(Filler), 0xCC);
    ok_eq_int(SystemPrng(First, 32), TRUE);
    ok(RtlCompareMemory(First, Filler, 32) != 32, "SystemPrng left the buffer untouched\n");
    ok_eq_hex(First[32], 0xCC);
    ok_eq_int(SystemPrng(Second, sizeof(Second)), TRUE);
    ok(RtlCompareMemory(First, Second, sizeof(Second)) != sizeof(Second), "two SystemPrng calls returned identical output\n");
    ok_eq_int(SystemPrng(Second, 0), TRUE);
    ok_eq_int(SystemPrng(NULL, 0), TRUE);

    KeRaiseIrql(APC_LEVEL, &OldIrql);
    RtlFillMemory(Second, sizeof(Second), 0xCC);
    ok_eq_int(SystemPrng(Second, sizeof(Second)), TRUE);
    KeLowerIrql(OldIrql);
    ok(RtlCompareMemory(Second, Filler, sizeof(Second)) != sizeof(Second), "SystemPrng at APC_LEVEL left the buffer untouched\n");

    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
    RtlFillMemory(Second, sizeof(Second), 0xCC);
    ok_eq_int(SystemPrng(Second, sizeof(Second)), TRUE);
    KeLowerIrql(OldIrql);
    ok(RtlCompareMemory(Second, Filler, sizeof(Second)) != sizeof(Second), "SystemPrng at DISPATCH_LEVEL left the buffer untouched\n");
}

/*
 * AES-GCM known answers. These are the canonical test cases from the GCM
 * specification (McGrew & Viega), the same vectors NIST SP800-38D is validated
 * against: case 2 (empty AAD, one block), case 4 (AES-128 with AAD and a
 * trailing partial block) and case 16 (AES-256 with AAD).
 */
static VOID
TestAesGcmVector(
    _In_ PCSTR Name,
    _In_reads_bytes_(KeySize) const UCHAR *KeyBytes,
    _In_ ULONG KeySize,
    _In_reads_bytes_(12) const UCHAR *Nonce,
    _In_reads_bytes_opt_(AuthDataSize) const UCHAR *AuthData,
    _In_ ULONG AuthDataSize,
    _In_reads_bytes_(DataSize) const UCHAR *PlainText,
    _In_reads_bytes_(DataSize) const UCHAR *CipherText,
    _In_ ULONG DataSize,
    _In_reads_bytes_(16) const UCHAR *ExpectedTag)
{
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO ModeInfo;
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_KEY_HANDLE Key = NULL;
    BCRYPT_AUTH_TAG_LENGTHS_STRUCT TagLengths;
    UCHAR Tag[16], Nonce2[12];
    PUCHAR Output;
    ULONG ResultSize = 0;
    ULONG Index;
    NTSTATUS Status;

    Output = ExAllocatePoolZero(NonPagedPool, DataSize != 0 ? DataSize : 1, TEST_TAG);
    if (!ok(Output != NULL, "%s: out of memory\n", Name))
        return;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_AES_ALGORITHM, NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Output, TEST_TAG);
        return;
    }

    Status = BCryptSetProperty(Algorithm, BCRYPT_CHAINING_MODE,
                               (PUCHAR)BCRYPT_CHAIN_MODE_GCM,
                               sizeof(BCRYPT_CHAIN_MODE_GCM), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);

    /* The provider must now advertise GCM and the tag sizes SP800-38D allows. */
    ResultSize = 0;
    Status = BCryptGetProperty(Algorithm, BCRYPT_AUTH_TAG_LENGTH,
                               (PUCHAR)&TagLengths, sizeof(TagLengths),
                               &ResultSize, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_ulong(ResultSize, (ULONG)sizeof(TagLengths));
    ok_eq_ulong(TagLengths.dwMinLength, 12UL);
    ok_eq_ulong(TagLengths.dwMaxLength, 16UL);

    Status = BCryptGenerateSymmetricKey(Algorithm, &Key, NULL, 0,
                                        (PUCHAR)KeyBytes, KeySize, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        /* Encrypt: ciphertext and tag must both match the published answer. */
        RtlZeroMemory(&ModeInfo, sizeof(ModeInfo));
        ModeInfo.cbSize = sizeof(ModeInfo);
        ModeInfo.dwInfoVersion = BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO_VERSION;
        RtlCopyMemory(Nonce2, Nonce, sizeof(Nonce2));
        ModeInfo.pbNonce = Nonce2;
        ModeInfo.cbNonce = sizeof(Nonce2);
        ModeInfo.pbAuthData = (PUCHAR)AuthData;
        ModeInfo.cbAuthData = AuthDataSize;
        ModeInfo.pbTag = Tag;
        ModeInfo.cbTag = sizeof(Tag);

        RtlFillMemory(Tag, sizeof(Tag), 0xcd);
        ResultSize = 0;
        Status = BCryptEncrypt(Key, (PUCHAR)PlainText, DataSize, &ModeInfo,
                               NULL, 0, Output, DataSize, &ResultSize, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok_eq_ulong(ResultSize, DataSize);
        CheckBytes(Name, Output, CipherText, DataSize);
        CheckBytes(Name, Tag, ExpectedTag, sizeof(Tag));

        /* Decrypt the published ciphertext and tag back to the plaintext. */
        RtlCopyMemory(Tag, ExpectedTag, sizeof(Tag));
        RtlZeroMemory(Output, DataSize);
        ResultSize = 0;
        Status = BCryptDecrypt(Key, (PUCHAR)CipherText, DataSize, &ModeInfo,
                               NULL, 0, Output, DataSize, &ResultSize, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok_eq_ulong(ResultSize, DataSize);
        CheckBytes(Name, Output, PlainText, DataSize);

        /*
         * Forgery: flip one bit of the tag. GCM must reject it with
         * STATUS_AUTH_TAG_MISMATCH and must not hand back any plaintext.
         */
        RtlCopyMemory(Tag, ExpectedTag, sizeof(Tag));
        Tag[0] ^= 0x01;
        RtlFillMemory(Output, DataSize, 0xa5);
        ResultSize = 0;
        Status = BCryptDecrypt(Key, (PUCHAR)CipherText, DataSize, &ModeInfo,
                               NULL, 0, Output, DataSize, &ResultSize, 0);
        ok_eq_hex(Status, STATUS_AUTH_TAG_MISMATCH);
        ok_eq_ulong(ResultSize, 0UL);
        /*
         * GCM must wipe the purported plaintext rather than reveal it, so the
         * buffer has to be all zeroes. Comparing it against the plaintext
         * instead would pass vacuously whenever the plaintext is itself zero,
         * as in case 2.
         */
        for (Index = 0; Index < DataSize; ++Index)
        {
            if (Output[Index] != 0)
                break;
        }
        ok(Index == DataSize,
           "%s: plaintext was released despite a bad tag\n", Name);

        /* A corrupted AAD must fail the same way. */
        if (AuthDataSize != 0)
        {
            PUCHAR BadAuth = ExAllocatePoolZero(NonPagedPool, AuthDataSize, TEST_TAG);

            if (BadAuth != NULL)
            {
                RtlCopyMemory(BadAuth, AuthData, AuthDataSize);
                BadAuth[0] ^= 0x80;
                RtlCopyMemory(Tag, ExpectedTag, sizeof(Tag));
                ModeInfo.pbAuthData = BadAuth;
                ResultSize = 0;
                Status = BCryptDecrypt(Key, (PUCHAR)CipherText, DataSize, &ModeInfo,
                                       NULL, 0, Output, DataSize, &ResultSize, 0);
                ok_eq_hex(Status, STATUS_AUTH_TAG_MISMATCH);
                ModeInfo.pbAuthData = (PUCHAR)AuthData;
                ExFreePoolWithTag(BadAuth, TEST_TAG);
            }
        }

        /* GCM is a stream mode: an IV argument is not how the nonce is passed. */
        RtlCopyMemory(Tag, ExpectedTag, sizeof(Tag));
        Status = BCryptEncrypt(Key, (PUCHAR)PlainText, DataSize, &ModeInfo,
                               Nonce2, sizeof(Nonce2), Output, DataSize,
                               &ResultSize, 0);
        ok_eq_hex(Status, STATUS_INVALID_PARAMETER);

        /* A tag shorter than SP800-38D allows must be refused. */
        ModeInfo.cbTag = 8;
        Status = BCryptEncrypt(Key, (PUCHAR)PlainText, DataSize, &ModeInfo,
                               NULL, 0, Output, DataSize, &ResultSize, 0);
        ok_eq_hex(Status, STATUS_INVALID_PARAMETER);
        ModeInfo.cbTag = sizeof(Tag);

        /* Chained calls are not implemented and must say so rather than lie. */
        ModeInfo.dwFlags = BCRYPT_AUTH_MODE_CHAIN_CALLS_FLAG;
        Status = BCryptEncrypt(Key, (PUCHAR)PlainText, DataSize, &ModeInfo,
                               NULL, 0, Output, DataSize, &ResultSize, 0);
        ok_eq_hex(Status, STATUS_NOT_SUPPORTED);
        ModeInfo.dwFlags = 0;

        /* Without the mode info there is no nonce or tag, so this cannot work. */
        Status = BCryptEncrypt(Key, (PUCHAR)PlainText, DataSize, NULL,
                               NULL, 0, Output, DataSize, &ResultSize, 0);
        ok_eq_hex(Status, STATUS_INVALID_PARAMETER);

        /* Size query: no output buffer, just the required length. */
        ResultSize = 0;
        Status = BCryptEncrypt(Key, (PUCHAR)PlainText, DataSize, &ModeInfo,
                               NULL, 0, NULL, 0, &ResultSize, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok_eq_ulong(ResultSize, DataSize);

        Status = BCryptDestroyKey(Key);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }

    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ExFreePoolWithTag(Output, TEST_TAG);
}

static VOID
TestAesGcm(VOID)
{
    /* GCM specification test case 2: AES-128, zero key, zero plaintext, no AAD. */
    static const UCHAR Key128Zero[16] = {0};
    static const UCHAR NonceZero[12] = {0};
    static const UCHAR PlainZero[16] = {0};
    static const UCHAR Cipher2[16] =
    {
        0x03, 0x88, 0xda, 0xce, 0x60, 0xb6, 0xa3, 0x92,
        0xf3, 0x28, 0xc2, 0xb9, 0x71, 0xb2, 0xfe, 0x78
    };
    static const UCHAR Tag2[16] =
    {
        0xab, 0x6e, 0x47, 0xd4, 0x2c, 0xec, 0x13, 0xbd,
        0xf5, 0x3a, 0x67, 0xb2, 0x12, 0x57, 0xbd, 0xdf
    };

    /* GCM specification test case 4: AES-128 with AAD and a 60-byte plaintext. */
    static const UCHAR Key128[16] =
    {
        0xfe, 0xff, 0xe9, 0x92, 0x86, 0x65, 0x73, 0x1c,
        0x6d, 0x6a, 0x8f, 0x94, 0x67, 0x30, 0x83, 0x08
    };
    static const UCHAR Nonce[12] =
    {
        0xca, 0xfe, 0xba, 0xbe, 0xfa, 0xce, 0xdb, 0xad,
        0xde, 0xca, 0xf8, 0x88
    };
    static const UCHAR AuthData[20] =
    {
        0xfe, 0xed, 0xfa, 0xce, 0xde, 0xad, 0xbe, 0xef,
        0xfe, 0xed, 0xfa, 0xce, 0xde, 0xad, 0xbe, 0xef,
        0xab, 0xad, 0xda, 0xd2
    };
    static const UCHAR Plain60[60] =
    {
        0xd9, 0x31, 0x32, 0x25, 0xf8, 0x84, 0x06, 0xe5,
        0xa5, 0x59, 0x09, 0xc5, 0xaf, 0xf5, 0x26, 0x9a,
        0x86, 0xa7, 0xa9, 0x53, 0x15, 0x34, 0xf7, 0xda,
        0x2e, 0x4c, 0x30, 0x3d, 0x8a, 0x31, 0x8a, 0x72,
        0x1c, 0x3c, 0x0c, 0x95, 0x95, 0x68, 0x09, 0x53,
        0x2f, 0xcf, 0x0e, 0x24, 0x49, 0xa6, 0xb5, 0x25,
        0xb1, 0x6a, 0xed, 0xf5, 0xaa, 0x0d, 0xe6, 0x57,
        0xba, 0x63, 0x7b, 0x39
    };
    static const UCHAR Cipher4[60] =
    {
        0x42, 0x83, 0x1e, 0xc2, 0x21, 0x77, 0x74, 0x24,
        0x4b, 0x72, 0x21, 0xb7, 0x84, 0xd0, 0xd4, 0x9c,
        0xe3, 0xaa, 0x21, 0x2f, 0x2c, 0x02, 0xa4, 0xe0,
        0x35, 0xc1, 0x7e, 0x23, 0x29, 0xac, 0xa1, 0x2e,
        0x21, 0xd5, 0x14, 0xb2, 0x54, 0x66, 0x93, 0x1c,
        0x7d, 0x8f, 0x6a, 0x5a, 0xac, 0x84, 0xaa, 0x05,
        0x1b, 0xa3, 0x0b, 0x39, 0x6a, 0x0a, 0xac, 0x97,
        0x3d, 0x58, 0xe0, 0x91
    };
    static const UCHAR Tag4[16] =
    {
        0x5b, 0xc9, 0x4f, 0xbc, 0x32, 0x21, 0xa5, 0xdb,
        0x94, 0xfa, 0xe9, 0x5a, 0xe7, 0x12, 0x1a, 0x47
    };

    /* GCM specification test case 16: AES-256 with the same AAD and plaintext. */
    static const UCHAR Key256[32] =
    {
        0xfe, 0xff, 0xe9, 0x92, 0x86, 0x65, 0x73, 0x1c,
        0x6d, 0x6a, 0x8f, 0x94, 0x67, 0x30, 0x83, 0x08,
        0xfe, 0xff, 0xe9, 0x92, 0x86, 0x65, 0x73, 0x1c,
        0x6d, 0x6a, 0x8f, 0x94, 0x67, 0x30, 0x83, 0x08
    };
    static const UCHAR Cipher16[60] =
    {
        0x52, 0x2d, 0xc1, 0xf0, 0x99, 0x56, 0x7d, 0x07,
        0xf4, 0x7f, 0x37, 0xa3, 0x2a, 0x84, 0x42, 0x7d,
        0x64, 0x3a, 0x8c, 0xdc, 0xbf, 0xe5, 0xc0, 0xc9,
        0x75, 0x98, 0xa2, 0xbd, 0x25, 0x55, 0xd1, 0xaa,
        0x8c, 0xb0, 0x8e, 0x48, 0x59, 0x0d, 0xbb, 0x3d,
        0xa7, 0xb0, 0x8b, 0x10, 0x56, 0x82, 0x88, 0x38,
        0xc5, 0xf6, 0x1e, 0x63, 0x93, 0xba, 0x7a, 0x0a,
        0xbc, 0xc9, 0xf6, 0x62
    };
    static const UCHAR Tag16[16] =
    {
        0x76, 0xfc, 0x6e, 0xce, 0x0f, 0x4e, 0x17, 0x68,
        0xcd, 0xdf, 0x88, 0x53, 0xbb, 0x2d, 0x55, 0x1b
    };

    TestAesGcmVector("AES-128-GCM case 2", Key128Zero, sizeof(Key128Zero),
                     NonceZero, NULL, 0,
                     PlainZero, Cipher2, sizeof(PlainZero), Tag2);
    TestAesGcmVector("AES-128-GCM case 4", Key128, sizeof(Key128),
                     Nonce, AuthData, sizeof(AuthData),
                     Plain60, Cipher4, sizeof(Plain60), Tag4);
    TestAesGcmVector("AES-256-GCM case 16", Key256, sizeof(Key256),
                     Nonce, AuthData, sizeof(AuthData),
                     Plain60, Cipher16, sizeof(Plain60), Tag16);
}

/*
 * HKDF known answers from RFC 5869 appendix A. Case 1 is the basic SHA-256
 * case, case 3 has a zero-length salt and info, which RFC 5869 section 2.2
 * defines as a salt of HashLen zero bytes rather than as an error.
 */
static VOID
TestHkdfVector(
    _In_ PCSTR Name,
    _In_reads_bytes_(IkmSize) const UCHAR *Ikm,
    _In_ ULONG IkmSize,
    _In_reads_bytes_opt_(SaltSize) const UCHAR *Salt,
    _In_ ULONG SaltSize,
    _In_reads_bytes_opt_(InfoSize) const UCHAR *Info,
    _In_ ULONG InfoSize,
    _In_reads_bytes_(OkmSize) const UCHAR *Okm,
    _In_ ULONG OkmSize)
{
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_KEY_HANDLE Key = NULL;
    BCryptBufferDesc Description;
    BCryptBuffer Buffers[1];
    PUCHAR Output;
    ULONG ResultSize = 0;
    NTSTATUS Status;

    Output = ExAllocatePoolZero(NonPagedPool, OkmSize, TEST_TAG);
    if (!ok(Output != NULL, "%s: out of memory\n", Name))
        return;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_HKDF_ALGORITHM, NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Output, TEST_TAG);
        return;
    }

    Status = BCryptGenerateSymmetricKey(Algorithm, &Key, NULL, 0,
                                        (PUCHAR)Ikm, IkmSize, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Buffers[0].BufferType = KDF_HKDF_INFO;
        Buffers[0].cbBuffer = InfoSize;
        Buffers[0].pvBuffer = (PVOID)Info;
        Description.ulVersion = BCRYPTBUFFER_VERSION;
        Description.cBuffers = 1;
        Description.pBuffers = Buffers;

        /* Deriving before the key is finalized must fail, not return garbage. */
        Status = BCryptKeyDerivation(Key, &Description, Output, OkmSize,
                                     &ResultSize, 0);
        ok_eq_hex(Status, STATUS_INVALID_HANDLE);

        /* Finalizing before the hash is chosen must fail too. */
        Status = BCryptSetProperty(Key, BCRYPT_HKDF_SALT_AND_FINALIZE,
                                   (PUCHAR)Salt, SaltSize, 0);
        ok_eq_hex(Status, STATUS_INVALID_HANDLE);

        /* An unsupported hash must be refused rather than silently substituted. */
        Status = BCryptSetProperty(Key, BCRYPT_HKDF_HASH_ALGORITHM,
                                   (PUCHAR)BCRYPT_MD5_ALGORITHM,
                                   sizeof(BCRYPT_MD5_ALGORITHM), 0);
        ok_eq_hex(Status, STATUS_NOT_SUPPORTED);

        Status = BCryptSetProperty(Key, BCRYPT_HKDF_HASH_ALGORITHM,
                                   (PUCHAR)BCRYPT_SHA256_ALGORITHM,
                                   sizeof(BCRYPT_SHA256_ALGORITHM), 0);
        ok_eq_hex(Status, STATUS_SUCCESS);

        /* Extract from the salt, then expand: the published answer. */
        Status = BCryptSetProperty(Key, BCRYPT_HKDF_SALT_AND_FINALIZE,
                                   (PUCHAR)Salt, SaltSize, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);

        /* A finalized key is immutable. */
        Status = BCryptSetProperty(Key, BCRYPT_HKDF_HASH_ALGORITHM,
                                   (PUCHAR)BCRYPT_SHA256_ALGORITHM,
                                   sizeof(BCRYPT_SHA256_ALGORITHM), 0);
        ok_eq_hex(Status, STATUS_INVALID_HANDLE);

        ResultSize = 0;
        Status = BCryptKeyDerivation(Key, &Description, Output, OkmSize,
                                     &ResultSize, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok_eq_ulong(ResultSize, OkmSize);
        CheckBytes(Name, Output, Okm, OkmSize);

        Status = BCryptDestroyKey(Key);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }

    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ExFreePoolWithTag(Output, TEST_TAG);
}

/*
 * The second way to finalize an HKDF key: the caller supplies a pseudo-random
 * key it already holds and skips extraction (RFC 5869 section 2.3). Feeding in
 * case 1's published PRK must reproduce case 1's output keying material.
 */
static VOID
TestHkdfPrk(
    _In_reads_bytes_(PrkSize) const UCHAR *Prk,
    _In_ ULONG PrkSize,
    _In_reads_bytes_(InfoSize) const UCHAR *Info,
    _In_ ULONG InfoSize,
    _In_reads_bytes_(OkmSize) const UCHAR *Okm,
    _In_ ULONG OkmSize)
{
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_KEY_HANDLE Key = NULL;
    BCryptBufferDesc Description;
    BCryptBuffer Buffers[1];
    PUCHAR Output;
    ULONG ResultSize = 0;
    NTSTATUS Status;

    Output = ExAllocatePoolZero(NonPagedPool, OkmSize, TEST_TAG);
    if (!ok(Output != NULL, "HKDF PRK: out of memory\n"))
        return;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_HKDF_ALGORITHM, NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Output, TEST_TAG);
        return;
    }

    Status = BCryptGenerateSymmetricKey(Algorithm, &Key, NULL, 0,
                                        (PUCHAR)Prk, PrkSize, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = BCryptSetProperty(Key, BCRYPT_HKDF_HASH_ALGORITHM,
                                   (PUCHAR)BCRYPT_SHA256_ALGORITHM,
                                   sizeof(BCRYPT_SHA256_ALGORITHM), 0);
        ok_eq_hex(Status, STATUS_SUCCESS);

        /* This property carries no value, so a value must be rejected. */
        Status = BCryptSetProperty(Key, BCRYPT_HKDF_PRK_AND_FINALIZE,
                                   (PUCHAR)Prk, PrkSize, 0);
        ok_eq_hex(Status, STATUS_INVALID_PARAMETER);

        Status = BCryptSetProperty(Key, BCRYPT_HKDF_PRK_AND_FINALIZE, NULL, 0, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);

        Buffers[0].BufferType = KDF_HKDF_INFO;
        Buffers[0].cbBuffer = InfoSize;
        Buffers[0].pvBuffer = (PVOID)Info;
        Description.ulVersion = BCRYPTBUFFER_VERSION;
        Description.cBuffers = 1;
        Description.pBuffers = Buffers;

        ResultSize = 0;
        Status = BCryptKeyDerivation(Key, &Description, Output, OkmSize,
                                     &ResultSize, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok_eq_ulong(ResultSize, OkmSize);
        CheckBytes("HKDF from a supplied PRK", Output, Okm, OkmSize);

        Status = BCryptDestroyKey(Key);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }

    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ExFreePoolWithTag(Output, TEST_TAG);
}

static VOID
TestHkdf(VOID)
{
    /* RFC 5869 appendix A.1: SHA-256 with a salt and an info string. */
    static const UCHAR Ikm1[22] =
    {
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b
    };
    static const UCHAR Salt1[13] =
    {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0a, 0x0b, 0x0c
    };
    static const UCHAR Info1[10] =
    {
        0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7,
        0xf8, 0xf9
    };
    static const UCHAR Prk1[32] =
    {
        0x07, 0x77, 0x09, 0x36, 0x2c, 0x2e, 0x32, 0xdf,
        0x0d, 0xdc, 0x3f, 0x0d, 0xc4, 0x7b, 0xba, 0x63,
        0x90, 0xb6, 0xc7, 0x3b, 0xb5, 0x0f, 0x9c, 0x31,
        0x22, 0xec, 0x84, 0x4a, 0xd7, 0xc2, 0xb3, 0xe5
    };
    static const UCHAR Okm1[42] =
    {
        0x3c, 0xb2, 0x5f, 0x25, 0xfa, 0xac, 0xd5, 0x7a,
        0x90, 0x43, 0x4f, 0x64, 0xd0, 0x36, 0x2f, 0x2a,
        0x2d, 0x2d, 0x0a, 0x90, 0xcf, 0x1a, 0x5a, 0x4c,
        0x5d, 0xb0, 0x2d, 0x56, 0xec, 0xc4, 0xc5, 0xbf,
        0x34, 0x00, 0x72, 0x08, 0xd5, 0xb8, 0x87, 0x18,
        0x58, 0x65
    };

    /* RFC 5869 appendix A.3: SHA-256 with a zero-length salt and info. */
    static const UCHAR Okm3[42] =
    {
        0x8d, 0xa4, 0xe7, 0x75, 0xa5, 0x63, 0xc1, 0x8f,
        0x71, 0x5f, 0x80, 0x2a, 0x06, 0x3c, 0x5a, 0x31,
        0xb8, 0xa1, 0x1f, 0x5c, 0x5e, 0xe1, 0x87, 0x9e,
        0xc3, 0x45, 0x4e, 0x5f, 0x3c, 0x73, 0x8d, 0x2d,
        0x9d, 0x20, 0x13, 0x95, 0xfa, 0xa4, 0xb6, 0x1a,
        0x96, 0xc8
    };

    TestHkdfVector("HKDF-SHA256 RFC 5869 case 1",
                   Ikm1, sizeof(Ikm1), Salt1, sizeof(Salt1),
                   Info1, sizeof(Info1), Okm1, sizeof(Okm1));
    TestHkdfVector("HKDF-SHA256 RFC 5869 case 3",
                   Ikm1, sizeof(Ikm1), NULL, 0,
                   NULL, 0, Okm3, sizeof(Okm3));
    TestHkdfPrk(Prk1, sizeof(Prk1), Info1, sizeof(Info1), Okm1, sizeof(Okm1));
}

/*
 * Regression: a key may be created on an algorithm handle that is still in CBC
 * mode and switched to GCM afterwards, which is legal CNG and a common
 * pattern. The GCM expanded key must already exist by then, because the secret
 * is not retained and cannot be expanded later. If it does not, GCM runs on a
 * zeroed key: the ciphertext and tag would not depend on the caller's key at
 * all, and nothing would report an error.
 */
static VOID
TestAesGcmModeSetOnKeyHandle(VOID)
{
    static const UCHAR Key128[16] =
    {
        0xfe, 0xff, 0xe9, 0x92, 0x86, 0x65, 0x73, 0x1c,
        0x6d, 0x6a, 0x8f, 0x94, 0x67, 0x30, 0x83, 0x08
    };
    static const UCHAR Nonce[12] =
    {
        0xca, 0xfe, 0xba, 0xbe, 0xfa, 0xce, 0xdb, 0xad,
        0xde, 0xca, 0xf8, 0x88
    };
    static const UCHAR Plain16[16] =
    {
        0xd9, 0x31, 0x32, 0x25, 0xf8, 0x84, 0x06, 0xe5,
        0xa5, 0x59, 0x09, 0xc5, 0xaf, 0xf5, 0x26, 0x9a
    };
    /* First block of GCM specification case 3, which shares this key and nonce. */
    static const UCHAR Cipher16[16] =
    {
        0x42, 0x83, 0x1e, 0xc2, 0x21, 0x77, 0x74, 0x24,
        0x4b, 0x72, 0x21, 0xb7, 0x84, 0xd0, 0xd4, 0x9c
    };
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO ModeInfo;
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_KEY_HANDLE Key = NULL;
    UCHAR Tag[16], Nonce2[12], Output[16];
    ULONG ResultSize = 0;
    NTSTATUS Status;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_AES_ALGORITHM, NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    /* Deliberately leave the algorithm handle in its default CBC mode. */
    Status = BCryptGenerateSymmetricKey(Algorithm, &Key, NULL, 0,
                                        (PUCHAR)Key128, sizeof(Key128), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        /* Switch this key, not the algorithm, to GCM. */
        Status = BCryptSetProperty(Key, BCRYPT_CHAINING_MODE,
                                   (PUCHAR)BCRYPT_CHAIN_MODE_GCM,
                                   sizeof(BCRYPT_CHAIN_MODE_GCM), 0);
        ok_eq_hex(Status, STATUS_SUCCESS);

        RtlZeroMemory(&ModeInfo, sizeof(ModeInfo));
        ModeInfo.cbSize = sizeof(ModeInfo);
        ModeInfo.dwInfoVersion = BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO_VERSION;
        RtlCopyMemory(Nonce2, Nonce, sizeof(Nonce2));
        ModeInfo.pbNonce = Nonce2;
        ModeInfo.cbNonce = sizeof(Nonce2);
        ModeInfo.pbTag = Tag;
        ModeInfo.cbTag = sizeof(Tag);

        ResultSize = 0;
        Status = BCryptEncrypt(Key, (PUCHAR)Plain16, sizeof(Plain16), &ModeInfo,
                               NULL, 0, Output, sizeof(Output), &ResultSize, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok_eq_ulong(ResultSize, (ULONG)sizeof(Output));
        CheckBytes("GCM set on the key handle", Output, Cipher16, sizeof(Output));

        Status = BCryptDestroyKey(Key);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }
    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

/*
 * Regression: with no payload, GCM degenerates to GMAC over the additional
 * data. A caller passing no output buffer must still have its tag checked,
 * rather than being told the message is authentic without looking.
 */
static VOID
TestAesGcmEmptyPayload(VOID)
{
    static const UCHAR Key128Zero[16] = {0};
    static const UCHAR NonceZero[12] = {0};
    /* GCM specification case 1: empty plaintext, empty AAD. */
    static const UCHAR Tag1[16] =
    {
        0x58, 0xe2, 0xfc, 0xce, 0xfa, 0x7e, 0x30, 0x61,
        0x36, 0x7f, 0x1d, 0x57, 0xa4, 0xe7, 0x45, 0x5a
    };
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO ModeInfo;
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_KEY_HANDLE Key = NULL;
    UCHAR Tag[16], Nonce2[12];
    ULONG ResultSize = 0;
    NTSTATUS Status;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_AES_ALGORITHM, NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = BCryptSetProperty(Algorithm, BCRYPT_CHAINING_MODE,
                               (PUCHAR)BCRYPT_CHAIN_MODE_GCM,
                               sizeof(BCRYPT_CHAIN_MODE_GCM), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = BCryptGenerateSymmetricKey(Algorithm, &Key, NULL, 0,
                                        (PUCHAR)Key128Zero, sizeof(Key128Zero), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(&ModeInfo, sizeof(ModeInfo));
        ModeInfo.cbSize = sizeof(ModeInfo);
        ModeInfo.dwInfoVersion = BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO_VERSION;
        RtlCopyMemory(Nonce2, NonceZero, sizeof(Nonce2));
        ModeInfo.pbNonce = Nonce2;
        ModeInfo.cbNonce = sizeof(Nonce2);
        ModeInfo.pbTag = Tag;
        ModeInfo.cbTag = sizeof(Tag);

        /* Encrypting nothing must still produce the GMAC tag. */
        RtlFillMemory(Tag, sizeof(Tag), 0xcd);
        ResultSize = 0xdeadbeef;
        Status = BCryptEncrypt(Key, NULL, 0, &ModeInfo, NULL, 0, NULL, 0,
                               &ResultSize, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok_eq_ulong(ResultSize, 0UL);
        CheckBytes("GMAC tag over an empty message", Tag, Tag1, sizeof(Tag));

        /* The right tag must verify. */
        RtlCopyMemory(Tag, Tag1, sizeof(Tag));
        Status = BCryptDecrypt(Key, NULL, 0, &ModeInfo, NULL, 0, NULL, 0,
                               &ResultSize, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);

        /* A wrong tag must NOT be reported as success just because there is
         * no output buffer to fill. */
        RtlCopyMemory(Tag, Tag1, sizeof(Tag));
        Tag[0] ^= 0x01;
        Status = BCryptDecrypt(Key, NULL, 0, &ModeInfo, NULL, 0, NULL, 0,
                               &ResultSize, 0);
        ok_eq_hex(Status, STATUS_AUTH_TAG_MISMATCH);

        Status = BCryptDestroyKey(Key);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }
    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

/*
 * Regression: an HKDF key holds its input keying material in a pool
 * allocation. Creating and destroying many of them must not grow the pool,
 * which is what a missing release in the destructor would do.
 */
static VOID
TestHkdfKeyLifetime(VOID)
{
    static const UCHAR Ikm[32] =
    {
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b
    };
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_KEY_HANDLE Key = NULL;
    NTSTATUS Status;
    ULONG Index;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_HKDF_ALGORITHM, NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    for (Index = 0; Index < 256; ++Index)
    {
        Status = BCryptGenerateSymmetricKey(Algorithm, &Key, NULL, 0,
                                            (PUCHAR)Ikm, sizeof(Ikm), 0);
        if (!NT_SUCCESS(Status))
            break;
        Status = BCryptSetProperty(Key, BCRYPT_HKDF_HASH_ALGORITHM,
                                   (PUCHAR)BCRYPT_SHA256_ALGORITHM,
                                   sizeof(BCRYPT_SHA256_ALGORITHM), 0);
        if (!NT_SUCCESS(Status))
            break;
        Status = BCryptSetProperty(Key, BCRYPT_HKDF_PRK_AND_FINALIZE, NULL, 0, 0);
        if (!NT_SUCCESS(Status))
            break;
        Status = BCryptDestroyKey(Key);
        if (!NT_SUCCESS(Status))
            break;
        Key = NULL;
    }
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_ulong(Index, 256UL);

    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

/*
 * Regression for the removal of the key mutex from the GCM paths. A provider
 * opened with BCRYPT_PROV_DISPATCH may be used at DISPATCH_LEVEL, which is
 * what a driver datapath does. While the GCM paths took a FAST_MUTEX this
 * bugchecked on the first call; it has to run clean now.
 *
 * The results are collected at DISPATCH_LEVEL and only checked after the IRQL
 * is lowered, because the test macros are not safe to run up there.
 */
static VOID
TestAesGcmAtDispatchLevel(VOID)
{
    static const UCHAR Key128[16] =
    {
        0xfe, 0xff, 0xe9, 0x92, 0x86, 0x65, 0x73, 0x1c,
        0x6d, 0x6a, 0x8f, 0x94, 0x67, 0x30, 0x83, 0x08
    };
    static const UCHAR Nonce[12] =
    {
        0xca, 0xfe, 0xba, 0xbe, 0xfa, 0xce, 0xdb, 0xad,
        0xde, 0xca, 0xf8, 0x88
    };
    static const UCHAR Plain16[16] =
    {
        0xd9, 0x31, 0x32, 0x25, 0xf8, 0x84, 0x06, 0xe5,
        0xa5, 0x59, 0x09, 0xc5, 0xaf, 0xf5, 0x26, 0x9a
    };
    static const UCHAR Cipher16[16] =
    {
        0x42, 0x83, 0x1e, 0xc2, 0x21, 0x77, 0x74, 0x24,
        0x4b, 0x72, 0x21, 0xb7, 0x84, 0xd0, 0xd4, 0x9c
    };
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO ModeInfo;
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_KEY_HANDLE Key = NULL;
    UCHAR Tag[16], Nonce2[12], Output[16], Plain[16];
    ULONG EncSize = 0, DecSize = 0;
    NTSTATUS EncStatus, DecStatus;
    KIRQL OldIrql, SeenIrql;
    NTSTATUS Status;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_AES_ALGORITHM, NULL,
                                         BCRYPT_PROV_DISPATCH);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = BCryptSetProperty(Algorithm, BCRYPT_CHAINING_MODE,
                               (PUCHAR)BCRYPT_CHAIN_MODE_GCM,
                               sizeof(BCRYPT_CHAIN_MODE_GCM), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = BCryptGenerateSymmetricKey(Algorithm, &Key, NULL, 0,
                                        (PUCHAR)Key128, sizeof(Key128), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(&ModeInfo, sizeof(ModeInfo));
        ModeInfo.cbSize = sizeof(ModeInfo);
        ModeInfo.dwInfoVersion = BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO_VERSION;
        RtlCopyMemory(Nonce2, Nonce, sizeof(Nonce2));
        ModeInfo.pbNonce = Nonce2;
        ModeInfo.cbNonce = sizeof(Nonce2);
        ModeInfo.pbTag = Tag;
        ModeInfo.cbTag = sizeof(Tag);

        KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
        SeenIrql = KeGetCurrentIrql();
        EncStatus = BCryptEncrypt(Key, (PUCHAR)Plain16, sizeof(Plain16),
                                  &ModeInfo, NULL, 0, Output, sizeof(Output),
                                  &EncSize, 0);
        DecStatus = BCryptDecrypt(Key, Output, sizeof(Output), &ModeInfo,
                                  NULL, 0, Plain, sizeof(Plain), &DecSize, 0);
        KeLowerIrql(OldIrql);

        ok_eq_hex(SeenIrql, DISPATCH_LEVEL);
        ok_eq_hex(EncStatus, STATUS_SUCCESS);
        ok_eq_ulong(EncSize, (ULONG)sizeof(Output));
        CheckBytes("GCM encrypt at DISPATCH_LEVEL", Output, Cipher16, sizeof(Output));
        ok_eq_hex(DecStatus, STATUS_SUCCESS);
        ok_eq_ulong(DecSize, (ULONG)sizeof(Plain));
        CheckBytes("GCM decrypt at DISPATCH_LEVEL", Plain, Plain16, sizeof(Plain));

        Status = BCryptDestroyKey(Key);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }
    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

/*
 * The two caller errors on the HKDF derive path: RFC 5869 caps the expand step
 * at 255 * HashLen octets, and a repeated info buffer is a caller mistake
 * rather than something to resolve by position.
 */
static VOID
TestHkdfCallerErrors(VOID)
{
    static const UCHAR Ikm[22] =
    {
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b
    };
    static const UCHAR Info[4] = { 0xf0, 0xf1, 0xf2, 0xf3 };
    /* SHA-256: 255 * 32 = 8160 is the most HKDF can produce. */
    static UCHAR TooMuch[8160 + 1];
    BCryptBufferDesc Description;
    BCryptBuffer Buffers[2];
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_KEY_HANDLE Key = NULL;
    ULONG ResultSize;
    NTSTATUS Status;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_HKDF_ALGORITHM, NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = BCryptGenerateSymmetricKey(Algorithm, &Key, NULL, 0,
                                        (PUCHAR)Ikm, sizeof(Ikm), 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = BCryptSetProperty(Key, BCRYPT_HKDF_HASH_ALGORITHM,
                                   (PUCHAR)BCRYPT_SHA256_ALGORITHM,
                                   sizeof(BCRYPT_SHA256_ALGORITHM), 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        Status = BCryptSetProperty(Key, BCRYPT_HKDF_PRK_AND_FINALIZE, NULL, 0, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);

        /* Exactly the cap must still work. */
        Buffers[0].BufferType = KDF_HKDF_INFO;
        Buffers[0].cbBuffer = sizeof(Info);
        Buffers[0].pvBuffer = (PVOID)Info;
        Description.ulVersion = BCRYPTBUFFER_VERSION;
        Description.cBuffers = 1;
        Description.pBuffers = Buffers;
        ResultSize = 0;
        Status = BCryptKeyDerivation(Key, &Description, TooMuch, 8160,
                                     &ResultSize, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok_eq_ulong(ResultSize, 8160UL);

        /* One octet more than RFC 5869 allows is the caller's error. */
        Status = BCryptKeyDerivation(Key, &Description, TooMuch, sizeof(TooMuch),
                                     &ResultSize, 0);
        ok_eq_hex(Status, STATUS_INVALID_PARAMETER);

        /* A repeated info buffer must be reported, not resolved by position. */
        Buffers[1].BufferType = KDF_HKDF_INFO;
        Buffers[1].cbBuffer = sizeof(Info);
        Buffers[1].pvBuffer = (PVOID)Info;
        Description.cBuffers = 2;
        Status = BCryptKeyDerivation(Key, &Description, TooMuch, 32,
                                     &ResultSize, 0);
        ok_eq_hex(Status, STATUS_INVALID_PARAMETER);

        Status = BCryptDestroyKey(Key);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }
    Status = BCryptCloseAlgorithmProvider(Algorithm, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

START_TEST(KsecBcrypt)
{
    LONG SuccessesBefore = ResultBuffer->Successes;
    LONG FailuresBefore = ResultBuffer->Failures;

    TestSha256();
    TestHmacSha256();
    TestAesCmac();
    TestAesCbcDecrypt();
    TestAesGcm();
    TestHkdf();
    TestAesGcmModeSetOnKeyHandle();
    TestAesGcmEmptyPayload();
    TestHkdfKeyLifetime();
    TestAesGcmAtDispatchLevel();
    TestHkdfCallerErrors();
    TestKdf(BCRYPT_PBKDF2_ALGORITHM, FALSE);
    TestKdf(Sp800108Algorithm, TRUE);
    TestRandom();
    TestRandomAtDispatch();
    TestDispatchProvider();
    TestSystemPrng();

    if (ResultBuffer->Failures == FailuresBefore)
    {
        DbgPrint("KSEC_BCRYPT_KMTEST_PASS checks=%ld\n",
                 ResultBuffer->Successes - SuccessesBefore);
    }
}
