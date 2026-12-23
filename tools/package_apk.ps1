param(
    [string]$ApkPath = (Join-Path $PSScriptRoot '..\dist\NEXBRIDGE-debug.apk'),
    [string]$OutputPath = (Join-Path $PSScriptRoot '..\dist\NEXBRIDGE-APK-partition.bin')
)

$apk = [System.IO.Path]::GetFullPath($ApkPath)
$output = [System.IO.Path]::GetFullPath($OutputPath)
$bytes = [System.IO.File]::ReadAllBytes($apk)
$partitionSize = 0x200000
$headerSize = 12
if ($bytes.Length -eq 0 -or $bytes.Length -gt $partitionSize - $headerSize) {
    throw "APK size $($bytes.Length) does not fit the 2 MiB partition."
}

$stream = [System.IO.File]::Create($output)
try {
    $magic = [System.Text.Encoding]::ASCII.GetBytes('NXAPK001')
    $size = [System.BitConverter]::GetBytes([uint32]$bytes.Length)
    $stream.Write($magic, 0, $magic.Length)
    $stream.Write($size, 0, $size.Length)
    $stream.Write($bytes, 0, $bytes.Length)
} finally {
    $stream.Dispose()
}

Write-Output "Packaged $($bytes.Length) APK bytes into $output"
