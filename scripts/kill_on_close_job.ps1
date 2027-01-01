# ctest를 띄우는 셸이 강제로 끊기면 ctest만 콘솔 없이 남아 다음 테스트를 계속 띄우고, 그때마다
# "응용 프로그램을 제대로 시작하지 못했습니다(0xc0000142)" 창이 뜬다. main 이전의 실패라 yr_test_launcher 가 막지 못하고,
# ctest는 자식을 기본 오류 모드로 만들므로 부모의 SetErrorMode 도 전달되지 않는다.
# 그래서 셸을 kill-on-close 잡에 넣는다. 셸이 어떻게 끝나든 이후에 띄운 프로세스가 함께 끝난다.
# 사용: Enter-KillOnCloseJob; try { & ctest ... } finally { Exit-KillOnCloseJob }
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class YrKillOnCloseJob {
    [StructLayout(LayoutKind.Sequential)]
    struct Basic { public long ProcessTime, JobTime; public uint Flags; public UIntPtr MinSet, MaxSet; public uint Active; public UIntPtr Affinity; public uint Priority, Scheduling; }
    [StructLayout(LayoutKind.Sequential)]
    struct Extended { public Basic Limits; public ulong Io0, Io1, Io2, Io3, Io4, Io5; public UIntPtr ProcessMemory, JobMemory, PeakProcess, PeakJob; }
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr CreateJobObjectW(IntPtr security, string name);
    [DllImport("kernel32.dll")] static extern bool SetInformationJobObject(IntPtr job, int kind, ref Extended limits, int size);
    [DllImport("kernel32.dll")] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll")] static extern IntPtr GetCurrentProcess();
    static IntPtr job = IntPtr.Zero;
    static bool Limit(uint flags) {
        var e = new Extended();
        e.Limits.Flags = flags;
        return SetInformationJobObject(job, 9, ref e, Marshal.SizeOf(typeof(Extended))); // JobObjectExtendedLimitInformation
    }
    public static bool Enter() {
        if (job != IntPtr.Zero) return true;
        job = CreateJobObjectW(IntPtr.Zero, null);
        if (job != IntPtr.Zero && Limit(0x2000) && AssignProcessToJobObject(job, GetCurrentProcess())) return true; // JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        Exit();
        return false;
    }
    // A process cannot leave its job, so the limit goes first: an interactive shell lives on, and so does what it starts later.
    public static void Exit() {
        if (job == IntPtr.Zero) return;
        if (Limit(0)) CloseHandle(job);
        job = IntPtr.Zero;
    }
}
"@

function Enter-KillOnCloseJob {
    if (-not [YrKillOnCloseJob]::Enter()) { Write-Warning "kill-on-close 잡을 만들지 못했습니다. 테스트 도중에 이 셸을 강제로 끊지 마십시오." }
}

function Exit-KillOnCloseJob { [YrKillOnCloseJob]::Exit() }
