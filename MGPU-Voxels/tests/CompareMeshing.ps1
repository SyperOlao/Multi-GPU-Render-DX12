# Pass -Bin to collect a fresh series, or omit it to summarize existing CSVs.
param(
    [Parameter(Mandatory)][string]$Results,
    [string]$Bin,
    [ValidateRange(1,100)][int]$Runs = 3,
    [ValidateSet('cpu','gpu')][string]$Generator = 'cpu'
)
$ErrorActionPreference = 'Stop'
$modes = @('cpu-greedy','gpu-merge','cpu-culling','gpu-culling')
if ($Bin) {
    $binPath = (Resolve-Path -LiteralPath $Bin).Path
    $exe = Join-Path $binPath 'MGPU-Voxels.exe'
    $csv = Join-Path $binPath 'voxel-benchmark.csv'
    if (Test-Path -LiteralPath $csv) { throw "Save the previous benchmark first: $csv" }
    $folder = (New-Item -ItemType Directory -Path $Results).FullName
    for ($run = 1; $run -le $Runs; ++$run) {
        $order = @(0,1,2,3)
        if ($run % 3 -eq 2) { $order = @(3,2,1,0) }
        if ($run % 3 -eq 0) { $order = @(2,3,0,1) }
        foreach ($size in 4,36) {
            foreach ($mode in $modes[$order]) {
                $flags = if ($size -eq 4) { '--benchmark' } else { '--benchmark-large' }
                $flags += " --generator $Generator"
                if ($mode -like 'gpu-*') { $flags += ' --gpu' }
                if ($mode -like '*-culling') { $flags += ' --culling' }
                $process = Start-Process -FilePath $exe -WorkingDirectory $binPath -ArgumentList $flags -WindowStyle Hidden -Wait -PassThru
                if ($process.ExitCode -ne 0 -or !(Test-Path -LiteralPath $csv)) { throw "Benchmark failed: $flags" }
                Move-Item -LiteralPath $csv -Destination (Join-Path $folder "$mode-$size-$run.csv")
            }
        }
    }
}

function Get-PercentileMs($Values, [double]$Fraction) {
    $sorted = @($Values | Sort-Object)
    $rank = [Math]::Max(1.0, [Math]::Ceiling($sorted.Count * $Fraction))
    return $sorted[$rank - 1].ToString('F4', [cultureinfo]::InvariantCulture)
}

$summary = foreach ($size in 4,36) {
    foreach ($mode in $modes) {
        $frames = foreach ($run in 1..$Runs) {
            $file = Join-Path $Results "$mode-$size-$run.csv"
            $rows = Import-Csv -LiteralPath $file
            if ($rows[0].mesher.Replace(' ','-') -ne $mode -or [int]$rows[0].chunks -ne $size) {
                throw "Wrong mode or scene size: $file"
            }
            if ([int]$rows[0].gpu_generation -ne [int]($Generator -eq 'gpu')) {
                throw "Unexpected generator or CPU fallback: $file"
            }
            $rows
        }
        foreach ($scene in 'F5','F7','F8') {
            $group = $frames | Where-Object scene -eq $scene
            $fill = $group | Where-Object phase -eq 'fill'
            $done = @($fill | Where-Object { [double]$_.latency_ms -gt 0 })
            $edit = @($group | Where-Object { $_.phase -eq 'edit' -and [double]$_.latency_ms -gt 0 })
            $move = @($group | Where-Object phase -eq 'motion')
            if ($done.Count -ne $Runs -or $edit.Count -ne 12*$Runs -or $move.Count -ne 240*$Runs) {
                throw "Incomplete series: $size $mode $scene"
            }
            $latency = [double[]]$done.latency_ms
            [pscustomobject]@{
                chunks = $size
                mesher = $mode
                generator = $Generator
                scene = $scene
                runs = $Runs
                fill_min_ms = Get-PercentileMs $latency 0
                fill_p50_ms = Get-PercentileMs $latency 0.5
                fill_max_ms = Get-PercentileMs $latency 1
                bytes_per_fill = ($fill | Measure-Object bytes -Sum).Sum / $Runs
                main_chunks = $done[0].main_chunks
                main_quads = $done[0].quads
                voxel_draws = $done[0].voxel_draws
                frame_p50_ms = Get-PercentileMs ([double[]]$move.frame_ms) 0.5
                frame_p95_ms = Get-PercentileMs ([double[]]$move.frame_ms) 0.95
                cpu_submit_p50_ms = Get-PercentileMs ([double[]]$move.cpu_submit_ms) 0.5
                gpu_p50_ms = Get-PercentileMs ([double[]]$move.gpu_ms) 0.5
                gpu_p95_ms = Get-PercentileMs ([double[]]$move.gpu_ms) 0.95
                peak_local_bytes = ($group | Where-Object phase -ne 'warmup' | Measure-Object local_vram_bytes -Maximum).Maximum
                edit_p50_ms = Get-PercentileMs ([double[]]$edit.latency_ms) 0.5
                edit_p95_ms = Get-PercentileMs ([double[]]$edit.latency_ms) 0.95
            }
        }
    }
}
$summary | Export-Csv -LiteralPath (Join-Path $Results 'summary.csv') -NoTypeInformation -Encoding Ascii
$summary
