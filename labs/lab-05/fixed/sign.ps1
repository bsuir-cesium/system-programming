param(
    [ValidateSet("x64", "ARM64")]
    [string]$Architecture = "x64"
)
$ErrorActionPreference = "Stop"
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw "Run PowerShell as administrator."
}
$driver = Join-Path $PSScriptRoot "bin\$Architecture\Lab5Driver.sys"
if (-not (Test-Path $driver)) { throw "Build the driver first: $driver" }
$tools = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" |
    Sort-Object { [version]$_.Directory.Parent.Name } -Descending
if (-not $tools) { throw "signtool.exe not found. Install Windows SDK." }
$signTool = $tools[0].FullName
$cert = Get-ChildItem Cert:\CurrentUser\My |
    Where-Object { $_.Subject -eq "CN=Lab5 Test Driver" -and
                  $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date).AddDays(1) } |
    Sort-Object NotAfter -Descending | Select-Object -First 1
if (-not $cert) {
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject "CN=Lab5 Test Driver" -CertStoreLocation Cert:\CurrentUser\My -KeyAlgorithm RSA -KeyLength 2048 -HashAlgorithm SHA256 -NotAfter (Get-Date).AddYears(1)
}
$publicCert = Join-Path $PSScriptRoot "Lab5Test.cer"
Export-Certificate -Cert $cert -FilePath $publicCert | Out-Null
Import-Certificate -FilePath $publicCert -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
Import-Certificate -FilePath $publicCert -CertStoreLocation Cert:\LocalMachine\TrustedPublisher | Out-Null
& $signTool sign /v /fd SHA256 /s My /sha1 $cert.Thumbprint $driver
if ($LASTEXITCODE -ne 0) { throw "Driver signing failed." }
& $signTool verify /v /pa $driver
if ($LASTEXITCODE -ne 0) { throw "Signature verification failed." }
Write-Host "Signed: $driver"
