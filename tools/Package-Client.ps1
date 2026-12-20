param([string]$Tag = '')
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $package = Get-Content tooth.json -Raw -Encoding UTF8 | ConvertFrom-Json
    $manifest = Get-Content bin/LHolo/manifest.json -Raw -Encoding UTF8 | ConvertFrom-Json
    $version = $package.version
    if ($version -notmatch '^26\.60\.0-sync-v1-rc\.\d+$' -or $version -ne $manifest.version -or
        $manifest.platform -ne 'client' -or $manifest.entry -ne 'LHolo.dll' -or $manifest.name -ne 'LHolo') {
        throw 'Mismatched client version or manifest'
    }
    if ($Tag -and $Tag -cne "v$version") {throw 'Release tag does not match manifest'}
    $settings = Get-Content .xmake/windows/x64/xmake.conf -Raw
    foreach ($option in 'mode = "release"','target_type = "client"','native_placement_qa = false','waterlogged_geometry_probe = false') {
        if (!$settings.Contains($option)) {throw "Missing release setting $option"}
    }
    $sha = git rev-parse HEAD
    $changes = git status --porcelain
    if (!$sha -or $LASTEXITCODE -or $changes) {throw 'Package from a clean source commit'}
    $compiler = (& clang-cl --version | Select-Object -First 1)
    $out = New-Item -ItemType Directory -Force -Path "dist/v$version"
    $deps = 'third-party-sources-26.60-reviewed.zip'
    $depPath = "build/rc7-deps/$deps"
    if (!(Test-Path -LiteralPath $depPath)) {
        gh release download v26.60.0-sync-v1-rc.6 --repo rometet/LHolo -p $deps -D build/rc7-deps
        if ($LASTEXITCODE) {throw 'Dependency source download failed'}
    }
    if ((Get-FileHash $depPath).Hash -ne '263fdee1ac799ec3e3f1454998942b0863bdae696dbdf52688cacc0daf3eb1c8') {
        throw 'Dependency source checksum mismatch'
    }
    Copy-Item -LiteralPath $depPath -Destination $out.FullName
    $source = "LHolo-source-v$version.zip"
    git archive --format=zip --prefix=LHolo/ --output="$out/$source" HEAD
    if ($LASTEXITCODE) {throw 'Source archive failed'}
    $client = 'LHolo-client-windows-x64.zip'
    if (!$package.variants[0].assets[0].urls[0].EndsWith("/$client") -or
        $package.variants[0].assets[0].placements[0].src -ne 'LHolo/') {throw 'Unexpected tooth layout'}
    $files = [ordered]@{}
    foreach ($name in 'LHolo.dll','manifest.json','LICENSE.imgui.txt','config.default.json') {
        $files[$name] = "bin/LHolo/$name"
    }
    foreach ($name in 'LICENSE','THIRD_PARTY_NOTICES.md','README.md','CHANGELOG.md','RELEASE_CANDIDATE.md') {
        $files[$name] = $name
    }
    foreach ($name in (git ls-files licenses)) { $files[$name] = $name }
    if (!$files.Contains('licenses/LeviLamina/COPYING')) {throw 'Missing license inventory'}
    if ((Get-FileHash $files['config.default.json']).Hash -ne (Get-FileHash config.default.json).Hash -or
        (Get-FileHash $files['LHolo.dll']).Hash -ne (Get-FileHash build/windows/x64/release/LHolo.dll).Hash) {
        throw 'Stale mod packer output'
    }
    $stream = [IO.File]::Open("$out/$client",[IO.FileMode]::Create)
    try {
        $zip = [IO.Compression.ZipArchive]::new($stream,[IO.Compression.ZipArchiveMode]::Create)
        try {
            foreach ($entry in $files.GetEnumerator()) {
                [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip,(Resolve-Path $entry.Value).Path,"LHolo/$($entry.Key)")
            }
        } finally { $zip.Dispose() }
    } finally { $stream.Dispose() }
    $info = [ordered]@{
        version=$version; source_commit=$sha; compiler=$compiler; minecraft='1.26.60.05'
        levilamina='26.60.8'; bedrockdata='v26.60.5-client.16'; target='windows-x64-release-client'
        native_placement_qa=$false; waterlogged_geometry_probe=$false
        dll_sha256=(Get-FileHash $files['LHolo.dll']).Hash
        client_sha256=(Get-FileHash "$out/$client").Hash
        source_sha256=(Get-FileHash "$out/$source").Hash
        dependencies_sha256=(Get-FileHash "$out/$deps").Hash
    }
    $info | ConvertTo-Json | Set-Content "$out/LHolo-BUILD_INFO.json" -Encoding utf8NoBOM
    $info
} finally { Pop-Location }
