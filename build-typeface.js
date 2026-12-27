// Build-time helper. Rasterize with ImageMagick, then assemble the embedded font.
const fs = require('fs');
const dir = '/tmp/recovery-panel-typeface';
if (process.argv[2] === 'prepare') {
  fs.mkdirSync(dir, {recursive:true});
  const draw = [];
  for (let c=32; c<=126; c++) {
    const s = String.fromCharCode(c);
    const q = c===39 ? '"\u0027"' : c===34 ? "'\"'" :
      "'" + (c===92 ? '\\\\' : s) + "'";
    draw.push(`text ${(c-32)*64+8},48 ${q}`);
  }
  fs.writeFileSync(`${dir}/draw`,draw.join(' '));
} else if (process.argv[2] === 'assemble' || process.argv[2] === 'assemble-mono') {
  const mono=process.argv[2]==='assemble-mono';
  const raw=fs.readFileSync(`${dir}/${mono?'gray-mono':'gray'}`), width=64*95;
  if(raw.length!==width*64) throw Error('Invalid raster dimensions');
  let out='/* Noto Sans rasterized ASCII. See FONT-LICENSE-NOTO. */\n';
  out+=`static const unsigned char ${mono?'mono_typeface':'typeface'}[95][64][64] = {\n`;
  for(let c=0;c<95;c++) {
    out+='{\n';
    for(let y=0;y<64;y++)
      out+='{'+Array.from(raw.subarray(y*width+c*64,y*width+(c+1)*64)).join(',')+'},\n';
    out+='},\n';
  }
  out+='};\n';
  fs.writeFileSync(mono?'mono-typeface.h':'typeface.h',out);
}
