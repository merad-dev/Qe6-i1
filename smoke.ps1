# اختبار تشغيل آلي: يشغل البرنامج بلا نافذة ويفحص الخادم المحلي (وبنموذج صغير إن وُجد)
param(
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Model = ""
)
$ErrorActionPreference = "Stop"
$base = "http://127.0.0.1:18511"
$data = Join-Path ([System.IO.Path]::GetTempPath()) ("qe5data-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force (Join-Path $data "models") | Out-Null
$modelPath = ""
if ($Model -and (Test-Path $Model)) {
    $modelPath = Join-Path $data "models\tiny.gguf"
    Copy-Item $Model $modelPath
}
$env:QE5_DATA_DIR = $data
$env:QE5_NO_UI = "1"

$proc = Start-Process -FilePath (Join-Path $Dir "Qe5I1.exe") -PassThru
try {
    $ok = $false
    for ($i = 0; $i -lt 30 -and -not $ok; $i++) {
        Start-Sleep -Seconds 1
        if ($proc.HasExited) { throw "البرنامج أُغلق فور التشغيل (غالبا dll ناقصة). ExitCode=$($proc.ExitCode)" }
        try { $ok = (Invoke-WebRequest "$base/api/ping" -UseBasicParsing).Content -eq "qe5i1-ok" } catch {}
    }
    if (-not $ok) { throw "الخادم المحلي لم يستجب" }
    Write-Host "OK: ping"

    $state = Invoke-RestMethod "$base/api/state"
    Write-Host "OK: state status=$($state.status) version=$($state.version) cores=$($state.cores)"

    if ($modelPath) {
        $q = "model=" + [uri]::EscapeDataString($modelPath) + "&ctx=512&threads=2"
        $r = Invoke-RestMethod -Method Post "$base/api/load?$q"
        if (-not $r.ok) { throw "فشل طلب التحميل" }
        $status = ""
        for ($i = 0; $i -lt 120; $i++) {
            Start-Sleep -Milliseconds 500
            $s = Invoke-RestMethod "$base/api/state"
            $status = $s.status
            if ($status -eq "ready" -or $status -eq "error") { break }
        }
        if ($status -ne "ready") { throw "فشل تحميل النموذج: $($s.error)" }
        Write-Host "OK: model loaded ($($s.info.desc))"

        $body = "system$([char]0x1f)You are a test bot$([char]0x1e)user$([char]0x1f)hello"
        $res = Invoke-WebRequest -Method Post "$base/api/chat?temp=0.7&topp=0.9&topk=20&repeat=1.05&max=16" -Body $body -ContentType "text/plain; charset=utf-8" -UseBasicParsing
        if ($res.Content -notmatch '"done":true') { throw "لم ينته البث بشكل صحيح" }
        if ($res.Content -match '"err":"(ctx|gen)"') { throw "خطأ توليد: $($Matches[1])" }
        Write-Host "OK: chat stream"
    }
    try { Invoke-RestMethod -Method Post "$base/api/quit" | Out-Null } catch {}
    $proc.WaitForExit(5000) | Out-Null
} finally {
    if (-not $proc.HasExited) { $proc.Kill() }
    Remove-Item -Recurse -Force $data -ErrorAction SilentlyContinue
}
