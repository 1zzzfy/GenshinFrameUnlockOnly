param(
    [Parameter(Mandatory=$true)][long]$WindowHandle,
    [Parameter(Mandatory=$true)][string]$OutputPath,
    [ValidateSet('print','screen')][string]$Method = 'print'
)
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class FrameUnlockWindowCapture {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr value);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hwnd, IntPtr hdc, uint flags);
}
"@
[void][FrameUnlockWindowCapture]::SetProcessDpiAwarenessContext([IntPtr](-4))
$rect = New-Object FrameUnlockWindowCapture+RECT
if (-not [FrameUnlockWindowCapture]::GetWindowRect([IntPtr]$WindowHandle, [ref]$rect)) { throw 'GetWindowRect failed' }
$width = $rect.Right - $rect.Left
$height = $rect.Bottom - $rect.Top
if ($width -le 0 -or $height -le 0) { throw 'Window has no visible bounds' }
$bitmap = New-Object System.Drawing.Bitmap($width, $height, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$graphics = [System.Drawing.Graphics]::FromImage($bitmap)
if ($Method -eq 'print') {
    $hdc = $graphics.GetHdc()
    try { $ok = [FrameUnlockWindowCapture]::PrintWindow([IntPtr]$WindowHandle, $hdc, 2) }
    finally { $graphics.ReleaseHdc($hdc) }
    if (-not $ok) { throw 'PrintWindow failed' }
} else {
    $graphics.CopyFromScreen($rect.Left, $rect.Top, 0, 0, (New-Object System.Drawing.Size($width, $height)), [System.Drawing.CopyPixelOperation]::SourceCopy)
}
$resolved = [System.IO.Path]::GetFullPath($OutputPath)
$bitmap.Save($resolved, [System.Drawing.Imaging.ImageFormat]::Png)
$graphics.Dispose()
$bitmap.Dispose()
[pscustomobject]@{ Output=$resolved; Width=$width; Height=$height; Bytes=(Get-Item -LiteralPath $resolved).Length; Method=$Method } | Format-List
