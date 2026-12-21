using System.IO;
using System.Runtime.InteropServices;
using System.Security.Cryptography;

namespace OcarinaQuest;

static partial class PcInstall
{
    const string ShaderPack = "OcarinaQuest.PcShaders";
    const int MaxPart = 1 << 30;

    [DllImport("oq-unpack.dll", CallingConvention = CallingConvention.Cdecl)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
    static extern int oq_unpack([In] byte[] src, int length, [Out] byte[] dest, int size, int filtered);

    // Decoding one resource at a time keeps the compiler out of the update path.
    static Stream OpenPayload(string name)
    {
        var stream = typeof(PcInstall).Assembly.GetManifestResourceStream(name)
            ?? throw new IOException("This build lacks a required PC VR component.");
        if (!CanImport && name == Payload) return stream; // Runtime-only builds
        using var reader = new BinaryReader(stream);
        if (reader.ReadUInt32() != 0x3150514f) throw new InvalidDataException("Invalid OQP1 header.");
        int size = reader.ReadInt32(), filtered = reader.ReadInt32();
        var expected = reader.ReadBytes(32);
        long length = stream.Length - stream.Position;
        if (size <= 0 || size > MaxPart || filtered < 0 || filtered > MaxPart ||
            expected.Length != 32 || length <= 0 || length > 250_000_000)
            throw new InvalidDataException("Invalid PC VR payload size.");
        var input = reader.ReadBytes((int)length);
        var output = GC.AllocateUninitializedArray<byte>(size);
        try {
            if (oq_unpack(input, input.Length, output, size, filtered) != 1 ||
                !CryptographicOperations.FixedTimeEquals(SHA256.HashData(output), expected))
                throw new InvalidDataException("A PC VR component failed verification. Download the installer again.");
        }
        catch (Exception ex) when (ex is DllNotFoundException or BadImageFormatException or EntryPointNotFoundException) {
            throw new IOException("The PC VR unpacker is missing or invalid. Download the complete installer again.", ex);
        }
        return new MemoryStream(output, writable: false);
    }

    internal static void CheckPayloads()
    {
        foreach (var name in new[] { Payload, ShaderPack, VrPack, CompilerPack })
            OpenPayload(name).Dispose();
    }
}
