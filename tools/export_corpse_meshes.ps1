param(
    [Parameter(Mandatory)][string]$GameRoot,
    [Parameter(Mandatory)][string]$OpenKhApps,
    [Parameter(Mandatory)][string]$Output
)
$ErrorActionPreference = 'Stop'
foreach ($lib in 'Xe.BinaryMapper','OpenKh.Common','OpenKh.Imaging','OpenKh.Ps2','OpenKh.Kh2','OpenKh.Egs') {
    [Reflection.Assembly]::LoadFrom((Join-Path $OpenKhApps "$lib.dll")) | Out-Null
}
$refs = @((Get-ChildItem "$PSHOME/ref/*.dll").FullName) + @(
    foreach ($lib in 'OpenKh.Kh2','OpenKh.Common','OpenKh.Imaging','OpenKh.Ps2','Xe.BinaryMapper') { Join-Path $OpenKhApps "$lib.dll" }
)
Add-Type -CompilerOptions /nowarn:1701 -ReferencedAssemblies $refs -TypeDefinition @'
using System;
using System.IO;
using System.Linq;
using OpenKh.Kh2;
using OpenKh.Kh2.Models;
using OpenKh.Imaging;
public static class CorpseMeshExporter {
    public static void Export(byte[] file, string output) {
        var bar = Bar.Read(new MemoryStream(file)).ToList();
        var model = ModelSkeletal.Read(bar.First(e => (int)e.Type == 4).Stream);
        var tex = ModelTexture.Read(bar.First(e => (int)e.Type == 7).Stream);
        var matrices = ModelCommon.GetBoneMatrices(model.Bones);
        using var writer = new BinaryWriter(File.Create(output + ".tmp"));
        writer.Write(model.Bones.Count);
        foreach (var bone in model.Bones) {
            writer.Write((int)bone.ParentIndex);
            var m = matrices[bone.Index];
            writer.Write(m.M41); writer.Write(m.M42); writer.Write(m.M43);
        }
        writer.Write(tex?.Images?.Count ?? 0);
        if (tex?.Images != null) foreach (var image in tex.Images) {
            writer.Write(image.Size.Width); writer.Write(image.Size.Height);
            writer.Write(ImageExtensions.ToBgra32(image));
        }
        var groups = model.Groups.Where(g=>g.Header.Alternative == 0).ToList();
        writer.Write(groups.Count);
        foreach (var g in groups) {
            writer.Write(g.Header.TextureIndex);
            writer.Write(g.Mesh.Vertices.Count);
            foreach (var v in g.Mesh.Vertices) {
                writer.Write(v.Position.X); writer.Write(v.Position.Y); writer.Write(v.Position.Z);
                writer.Write(v.U / 4096f); writer.Write(v.V / 4096f);
                writer.Write(v.BPositions.OrderByDescending(b=>b.Position.W).First().BoneIndex);
            }
            writer.Write(g.Mesh.Triangles.Count);
            foreach (var tri in g.Mesh.Triangles) foreach (int index in tri) writer.Write(index);
        }
        writer.Close();
        File.Move(output + ".tmp", output, true);
    }
}
'@
[IO.Directory]::CreateDirectory($Output) | Out-Null
$wanted = @{}
$index = Get-Content (Join-Path $OpenKhApps 'resources/kh2idx.txt')
foreach ($path in $index) {
    if ($path -cnotmatch '^obj/(M_(?:EX\d{3}(?:_(?:NM|TR|WI|AL|MU|DC|HB|GM|HB_GM|HALLOWEEN(?:_NM)?|CHRISTMAS(?:_NM)?))?|AL020_(?:FIRE|ICEE)2?|BB010_(?:AX|SWORD)))\.mdlx$') { continue }
    $name = $Matches[1]
    if ($name -match '^M_EX(?:350|850|860|870)$') { continue } # challenge actor, weapon and effect
    $key = [Convert]::ToHexString([Security.Cryptography.MD5]::HashData([Text.Encoding]::UTF8.GetBytes($path)))
    $wanted[$key] = $name
}
foreach ($path in '00effect.bar','obj/P_EX100.a.us') {
    $key=[Convert]::ToHexString([Security.Cryptography.MD5]::HashData([Text.Encoding]::UTF8.GetBytes($path)))
    $wanted[$key]=[IO.Path]::GetFileName($path)
}
foreach ($hed in Get-ChildItem (Join-Path $GameRoot 'Image/dt') -Filter 'kh2_*.hed') {
    $hs=[IO.File]::OpenRead($hed.FullName)
    $pkg=[IO.File]::OpenRead([IO.Path]::ChangeExtension($hed.FullName,'pkg'))
    try {
        foreach ($entry in [OpenKh.Egs.Hed]::Read($hs)) {
            $name=$wanted[[Convert]::ToHexString($entry.MD5)]
            if (!$name) {continue}
            $path=Join-Path $Output "$name.mesh"
            $pkg.Position=$entry.Offset
            $asset=[OpenKh.Egs.EgsHdAsset]::new($pkg)
            if ($name -in '00effect.bar','P_EX100.a.us') {
                [IO.File]::WriteAllBytes((Join-Path $Output $name),$asset.OriginalData)
                continue
            }
            [CorpseMeshExporter]::Export($asset.OriginalData,$path)
            foreach ($tex in $asset.Assets) {
                if ($tex -match "^-[0-9]+\.dds$") {
                    [IO.File]::WriteAllBytes((Join-Path $Output "$name$tex"), $asset.RemasteredAssetsDecompressedData[$tex])
                }
            }
        }
    } finally { $hs.Dispose(); $pkg.Dispose() }
}
