param([string]$ProjectRoot=(Split-Path -Parent $PSScriptRoot))
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
$entries=Get-Content -LiteralPath (Join-Path $PSScriptRoot 'formation-icons.json') -Raw | ConvertFrom-Json
$destination=Join-Path $ProjectRoot 'assets/icons/source'
$originals=Join-Path $destination 'generated/order-originals'
New-Item -ItemType Directory -Path $originals -Force | Out-Null
foreach($entry in $entries) {
    $sourcePath=if([IO.Path]::IsPathRooted($entry.source)){$entry.source}else{Join-Path $ProjectRoot $entry.source}
    $inputIcon=[Drawing.Bitmap]::new($sourcePath)
    $left=$inputIcon.Width; $top=$inputIcon.Height; $right=-1; $bottom=-1
    for($y=0;$y -lt $inputIcon.Height;++$y) {
        for($x=0;$x -lt $inputIcon.Width;++$x) {
            if($inputIcon.GetPixel($x,$y).A -le 8){continue}
            $left=[Math]::Min($left,$x);$top=[Math]::Min($top,$y)
            $right=[Math]::Max($right,$x);$bottom=[Math]::Max($bottom,$y)
        }
    }
    if($right -lt $left){throw 'Empty generated icon'}
    if($inputIcon.GetPixel(0,0).A -gt 8){throw ('Expected transparent background: '+$entry.name)}
    $width=$right-$left+1;$height=$bottom-$top+1
    $scale=224.0/[Math]::Max($width,$height)
    $w=[int][Math]::Round($width*$scale);$h=[int][Math]::Round($height*$scale)
    $outputIcon=[Drawing.Bitmap]::new(256,256,[Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $graphics=[Drawing.Graphics]::FromImage($outputIcon)
    $graphics.Clear([Drawing.Color]::Transparent)
    $graphics.CompositingMode=[Drawing.Drawing2D.CompositingMode]::SourceCopy
    $graphics.InterpolationMode=[Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $graphics.DrawImage($inputIcon,[Drawing.Rectangle]::new([int]((256-$w)/2),[int]((256-$h)/2),$w,$h),
        [Drawing.Rectangle]::new($left,$top,$width,$height),[Drawing.GraphicsUnit]::Pixel)
    $graphics.Dispose()
    $outputIcon.Save((Join-Path $destination ($entry.name+'.png')),[Drawing.Imaging.ImageFormat]::Png)
    $outputIcon.Dispose();$inputIcon.Dispose()
    Write-Output ('Imported '+$entry.name)
}
