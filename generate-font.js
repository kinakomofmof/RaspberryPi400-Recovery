// Build-time helper. See README for rasterization requirements.
const fs = require('fs');
const dir = '/tmp/recovery-panel-font';
if (process.argv[2] === 'prepare') {
  fs.mkdirSync(dir,{recursive:true});
  for (const scale of [1,2,3,5]) {
    const draw=[];
    for (let c=32;c<=126;c++) {
      // Use double quotes for apostrophe and escape the backslash.
      const s=String.fromCharCode(c);
      const quoted=c===39 ? '"\u0027"' : c===34 ? "'\"'" :
        "'" + (c===92 ? '\\\\' : s) + "'";
      draw.push(`text ${(c-32)*6*scale},${7*scale} ${quoted}`);
    }
    fs.writeFileSync(`${dir}/draw-${scale}`,draw.join(' '));
  }
} else if (process.argv[2] === 'assemble') {
  let header='/* DejaVu Sans rasterized ASCII. See FONT-LICENSE. */\n';
  for (const scale of [1,2,3,5]) {
    const w=6*scale,h=9*scale,width=w*95;
    const data=fs.readFileSync(`${dir}/gray-${scale}`);
    if(data.length!==width*h) throw Error('Unexpected atlas size');
    header+=`static const unsigned char atlas_${scale}[${95*w*h}] = {\n`;
    for(let c=0;c<95;c++) for(let y=0;y<h;y++) {
      const start=y*width+c*w;
      header+=Array.from(data.subarray(start,start+w)).join(',')+',\n';
    }
    header+='};\n';
  }
  fs.writeFileSync('atlas.h',header);
}
