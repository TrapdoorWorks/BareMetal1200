# SPDX-License-Identifier: GPL-2.0-only
# Windows' own VHD code (virtdisk.dll) from PowerShell, for windows.ps1. Needs no administrator: nothing is attached.
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class VDisk {
    [StructLayout(LayoutKind.Sequential)]
    public struct StorageType { public uint DeviceId; public Guid VendorId; }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct CreateParameters {
        public int Version; public int Pad; public Guid UniqueId; public ulong MaximumSize;
        public uint BlockSize; public uint SectorSize;
        [MarshalAs(UnmanagedType.LPWStr)] public string ParentPath;
        [MarshalAs(UnmanagedType.LPWStr)] public string SourcePath;
    }
    [StructLayout(LayoutKind.Sequential)]
    public struct Parameters1 { public int Version; public uint Depth; }
    [DllImport("virtdisk.dll", CharSet = CharSet.Unicode)]
    static extern uint CreateVirtualDisk(ref StorageType type, string path, uint access, IntPtr sd, uint flags,
        uint provider, ref CreateParameters p, IntPtr overlapped, out IntPtr handle);
    [DllImport("virtdisk.dll", CharSet = CharSet.Unicode)]
    static extern uint OpenVirtualDisk(ref StorageType type, string path, uint access, uint flags,
        ref Parameters1 p, out IntPtr handle);
    [DllImport("virtdisk.dll")]
    static extern uint MergeVirtualDisk(IntPtr handle, uint flags, ref Parameters1 p, IntPtr overlapped);
    [DllImport("virtdisk.dll")]
    static extern uint GetVirtualDiskInformation(IntPtr handle, ref uint size, IntPtr info, out uint used);
    [DllImport("kernel32.dll")]
    static extern bool CloseHandle(IntPtr h);

    static StorageType Vhd() {
        return new StorageType { DeviceId = 2, VendorId = new Guid("EC984AEC-A0F9-47e9-901F-71415A66345B") };
    }
    public static uint Create(string path, ulong size, string parent) {
        var t = Vhd(); IntPtr h;
        if (String.IsNullOrEmpty(parent)) parent = null;              // PowerShell hands $null over as ""
        var p = new CreateParameters { Version = 1, MaximumSize = size, ParentPath = parent };
        uint flags = (parent == null) ? 1u : 0u;      // full allocation: a fixed disk
        uint e = CreateVirtualDisk(ref t, path, 0x003f0000, IntPtr.Zero, flags, 0, ref p, IntPtr.Zero, out h);
        if (e == 0) CloseHandle(h);
        return e;
    }
    // one item of information as bytes (the union starts 8 bytes in), or null and the error
    public static byte[] Info(string path, int which, out uint error) {
        var t = Vhd(); IntPtr h;
        var p = new Parameters1 { Version = 1, Depth = 1 };
        error = OpenVirtualDisk(ref t, path, 0x00080000, 0, ref p, out h);
        if (error != 0) return null;
        uint size = 4096, used;
        IntPtr mem = Marshal.AllocHGlobal(4096);
        for (int i = 0; i < 4096; i++) Marshal.WriteByte(mem, i, 0);
        Marshal.WriteInt32(mem, which);
        error = GetVirtualDiskInformation(h, ref size, mem, out used);
        byte[] b = new byte[4096];
        Marshal.Copy(mem, b, 0, 4096);
        Marshal.FreeHGlobal(mem);
        CloseHandle(h);
        return error == 0 ? b : null;
    }
    public static uint Merge(string path) {
        var t = Vhd(); IntPtr h;
        var p = new Parameters1 { Version = 1, Depth = 2 };
        uint e = OpenVirtualDisk(ref t, path, 0x00200000 | 0x00080000, 0, ref p, out h);
        if (e != 0) return e;
        var m = new Parameters1 { Version = 1, Depth = 1 };
        e = MergeVirtualDisk(h, 0, ref m, IntPtr.Zero);
        CloseHandle(h);
        return e;
    }
}
'@
