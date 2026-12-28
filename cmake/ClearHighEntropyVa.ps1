param(
    [Parameter(Mandatory = $true, Position = 0, ValueFromRemainingArguments = $true)]
    [string[]]$Dll
)

$ErrorActionPreference = 'Stop'
foreach ($p in $Dll) {
    $fs = [System.IO.File]::Open(
        $p,
        [System.IO.FileMode]::Open,
        [System.IO.FileAccess]::ReadWrite,
        [System.IO.FileShare]::None)
    try {
        $fs.Position = 0x3C
        $b = New-Object byte[] 4
        if ($fs.Read($b, 0, 4) -ne 4) { throw "bad DOS header: $p" }
        $lfanew = [BitConverter]::ToInt32($b, 0)
        $pos = $lfanew + 24 + 70
        $fs.Position = $pos
        $w = New-Object byte[] 2
        if ($fs.Read($w, 0, 2) -ne 2) { throw "bad PE header: $p" }
        $ch = [BitConverter]::ToUInt16($w, 0)
        # IMAGE_DLLCHARACTERISTICS_HIGH_ENTROPY_VA = 0x0020
        # IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE    = 0x0040
        $ch = $ch -band 0xFF9F
        $nb = [BitConverter]::GetBytes([uint16]$ch)
        $fs.Position = $pos
        [void]$fs.Write($nb, 0, 2)
        $fs.Flush()
    } finally {
        $fs.Close()
    }
}
