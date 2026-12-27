// Build-time helper: node build-japanese-font.js prepare|assemble
// Rasterize draw-N files with DroidSansFallbackFull.ttf at 20px in 24px cells.
const fs=require('fs'), dir='/tmp/recovery-panel-jp-font';
const batch=200, cell=24;
if(process.argv[2]==='prepare') {
 fs.mkdirSync(dir,{recursive:true});
 const decoder=new TextDecoder('euc-jp'), chars=new Set();
 for(let a=0xa1;a<=0xfe;a++) for(let b=0xa1;b<=0xfe;b++) {
  const s=decoder.decode(Uint8Array.of(a,b)), cp=s.codePointAt(0);
  if(s.length===1&&cp!==0xfffd&&cp>127) chars.add(cp);
 }
 const codes=[...chars].sort((a,b)=>a-b);
 fs.writeFileSync(dir+'/codes.json',JSON.stringify(codes));
 for(let i=0;i<codes.length;i+=batch) {
  const draw=codes.slice(i,i+batch).map((cp,j)=>
   `text ${j*cell+2},19 "${String.fromCodePoint(cp).replace(/["\\]/g,'\\$&')}"`);
  fs.writeFileSync(dir+'/draw-'+(i/batch),draw.join(' '));
 }
 console.log(Math.ceil(codes.length/batch));
} else if(process.argv[2]==='assemble') {
 const codes=JSON.parse(fs.readFileSync(dir+'/codes.json'));
 const out=Buffer.alloc(codes.length*cell*cell);
 for(let i=0;i<codes.length;i+=batch) {
  const n=Math.min(batch,codes.length-i), raw=fs.readFileSync(dir+'/gray-'+(i/batch));
  if(raw.length!==n*cell*cell) throw Error('Invalid batch '+i);
  for(let j=0;j<n;j++) for(let y=0;y<cell;y++)
   raw.copy(out,(i+j)*cell*cell+y*cell,y*n*cell+j*cell,y*n*cell+(j+1)*cell);
 }
 fs.writeFileSync('jp-font.bin',out);
 fs.writeFileSync('jp-font-map.h',
  'static const uint32_t jp_codes[]={\n'+codes.join(',')+'\n};\n');
}
