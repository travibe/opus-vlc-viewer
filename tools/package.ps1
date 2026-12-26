# PowerShell 7. Package only the reviewed files. Keep user content and logs out.
param([string]$OutputDirectory = "package")
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$base = 'OpusVlcViewer-1.0.0-rc.7-dev.9-win-x64'
$hashes = [ordered]@{}
$files = [ordered]@{
    'OpusVlcViewer.dll' = 'dist/OpusVlcViewer.dll'
    'OpusVlcPlayer.exe' = 'dist/OpusVlcPlayer.exe'
    'OpusVlc/MediaInfo.dll' = 'dist/OpusVlc/MediaInfo.dll'
    'OpusVlc/MediaInfo-License.html' = 'dist/OpusVlc/MediaInfo-License.html'
    'INSTALL.txt' = 'INSTALL.txt'
}
foreach ($entry in $files.GetEnumerator()) {
    $file = Get-Item -LiteralPath (Join-Path $root $entry.Value)
    $hashes[$entry.Key] = (Get-FileHash -LiteralPath $file.FullName).Hash
    if ($entry.Key -match '^OpusVlc\w+\.(dll|exe)$') {
        if ($file.VersionInfo.ProductVersion -ne '1.0.0-rc.7-dev.9' -or $file.VersionInfo.OriginalFilename -ne $file.Name) { throw 'Version mismatch' }
        $bytes = [IO.File]::ReadAllBytes($file.FullName)
        if ([BitConverter]::ToUInt16($bytes,[BitConverter]::ToInt32($bytes,60)+4) -ne 0x8664) { throw 'Expected x64' }
        foreach ($encoding in [Text.Encoding]::ASCII,[Text.Encoding]::Unicode) {
            if ($encoding.GetString($bytes) -match '(?i)[A-Z]:\\Users\\|\.pdb\b|github_pat_|ghp_[A-Za-z0-9]{25}') { throw 'Review binary paths or credentials' }
        }
    }
}
if ($hashes['OpusVlc/MediaInfo.dll'] -ne '8AA4687977E8624DC78504D83C51BEC9FC6CA6A1DF01444FB51D0B61F4C8B29C' -or
    $hashes['OpusVlc/MediaInfo-License.html'] -ne 'DA6D89C8E74013FA1BE6065EF6B04C7198292100EAE1C81703D6B80A3F81ABEE') { throw 'MediaInfo input mismatch' }
$out = (New-Item -ItemType Directory -Force -Path $OutputDirectory).FullName
$zip = Join-Path $out "$base.zip"
$archive = [IO.Compression.ZipFile]::Open($zip,'Create')
try {
    foreach ($item in $files.GetEnumerator()) {
        $entry = $archive.CreateEntry($item.Key)
        $entry.LastWriteTime = [DateTimeOffset]'2000-01-01T00:00:00Z'
        $inputFile = [IO.File]::OpenRead((Join-Path $root $item.Value))
        try {
            $stream = $entry.Open()
            try { $inputFile.CopyTo($stream) } finally { $stream.Dispose() }
        } finally { $inputFile.Dispose() }
    }
} finally { $archive.Dispose() }
$archive = [IO.Compression.ZipFile]::OpenRead($zip)
try {
    if ($archive.Entries.Count -ne $files.Count) { throw 'Invalid file count' }
    foreach ($item in $archive.Entries) {
        $stream = $item.Open()
        try { $digest = (Get-FileHash -InputStream $stream).Hash } finally { $stream.Dispose() }
        if ($digest -ne $hashes[$item.FullName]) { throw 'Archive verification failed' }
    }
} finally { $archive.Dispose() }
$hashes["$base.zip"] = (Get-FileHash -LiteralPath $zip).Hash
$hashes.GetEnumerator() | ForEach-Object { "$($_.Value)  $($_.Key)" } | Tee-Object -FilePath "$out/SHA256SUMS.txt"
