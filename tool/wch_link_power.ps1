<#
.SYNOPSIS
    Enable or disable the 3.3V and 5V outputs of a WCH-LinkE in RISC-V mode.

.DESCRIPTION
    Uses McuCompilerDll.dll from WCH-LinkUtility v3.2. The script must run in
    32-bit PowerShell; it relaunches itself under SysWOW64 PowerShell when needed.

    The DLL's link-type flag is forced to 2 (LinkE) because OpenDevice() does not
    initialize it and GetDeviceMode() fails in single-wire mode. The offset
    0x179980 is tied to the bundled McuCompilerDll.dll (WCH-LinkUtility v3.2);
    re-check it if the DLL is updated.

    The output state is not guaranteed to survive USB replug / power-cycle.
    Run the script again after re-plugging the Link.

.PARAMETER State
    Off (default) disables both outputs; On enables both.

.PARAMETER DllDir
    Directory containing McuCompilerDll.dll and libusb-1.0.dll.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File tool\wch_link_power.ps1 -State Off

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File tool\wch_link_power.ps1 -State On
#>
param(
    [ValidateSet('Off', 'On')]
    [string]$State = 'Off',
    [string]$DllDir = 'F:\WCH-LinkUtility'
)

if ([IntPtr]::Size -ne 4) {
    $ps32 = Join-Path $env:WINDIR 'SysWOW64\WindowsPowerShell\v1.0\powershell.exe'
    if (-not (Test-Path $ps32)) { throw "32-bit PowerShell not found: $ps32" }
    & $ps32 -NoProfile -ExecutionPolicy Bypass -File $PSCommandPath -State $State -DllDir $DllDir
    exit $LASTEXITCODE
}

$ErrorActionPreference = 'Stop'
$dll = Join-Path $DllDir 'McuCompilerDll.dll'
$usb = Join-Path $DllDir 'libusb-1.0.dll'
if (-not (Test-Path $dll)) { throw "McuCompilerDll.dll not found: $dll" }
if (-not (Test-Path $usb)) { throw "libusb-1.0.dll not found: $usb" }

Set-Location $DllDir
[Environment]::CurrentDirectory = $DllDir
$env:PATH = "$DllDir;" + $env:PATH

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class WchLinkPower {
    [DllImport("McuCompilerDll.dll", CallingConvention = CallingConvention.Cdecl)]
    public static extern int McuCompiler_EnumLink();
    [DllImport("McuCompilerDll.dll", CallingConvention = CallingConvention.Cdecl)]
    public static extern int McuCompiler_SetLinkIndex(int index);
    [DllImport("McuCompilerDll.dll", CallingConvention = CallingConvention.Cdecl)]
    public static extern int McuCompiler_OpenDevice();
    [DllImport("McuCompilerDll.dll", CallingConvention = CallingConvention.Cdecl)]
    public static extern int McuCompiler_Opt33VOut(int enable);
    [DllImport("McuCompilerDll.dll", CallingConvention = CallingConvention.Cdecl)]
    public static extern int McuCompiler_Opt50VOut(int enable);
    [DllImport("McuCompilerDll.dll", CallingConvention = CallingConvention.Cdecl)]
    public static extern int McuCompiler_CloseDevice();
    [DllImport("kernel32.dll", CharSet = CharSet.Ansi)]
    public static extern IntPtr GetModuleHandle(string name);
}
"@

$count = [WchLinkPower]::McuCompiler_EnumLink()
Write-Host "WCH-Link (RV) count: $count"
if ($count -lt 1) {
    throw "No WCH-Link in RISC-V mode found. Switch the Link to WCH-LinkRV first."
}

[void][WchLinkPower]::McuCompiler_SetLinkIndex(0)
$open = [WchLinkPower]::McuCompiler_OpenDevice()
if ($open -ne 0) {
    throw "McuCompiler_OpenDevice failed: $open"
}

$base = [WchLinkPower]::GetModuleHandle("McuCompilerDll.dll")
$typeAddr = [IntPtr]($base.ToInt64() + 0x179980)
[Runtime.InteropServices.Marshal]::WriteInt32($typeAddr, 2)  # 2 = LinkE

$enable = if ($State -eq 'On') { 1 } else { 0 }
$r33 = [WchLinkPower]::McuCompiler_Opt33VOut($enable)
$r5  = [WchLinkPower]::McuCompiler_Opt50VOut($enable)
[void][WchLinkPower]::McuCompiler_CloseDevice()

Write-Host ("3.3V {0}: {1}" -f $State, $r33)
Write-Host ("5V   {0}: {1}" -f $State, $r5)
if ($r33 -ne 0 -or $r5 -ne 0) { exit 1 }
exit 0
