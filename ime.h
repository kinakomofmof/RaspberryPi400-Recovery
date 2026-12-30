/* Offline romaji composition and SKK dictionary lookup. */
#ifndef RP_SKK_PATH
#define RP_SKK_PATH "/usr/share/recovery-panel/SKK-JISYO.L.utf8"
#endif
static void (*ime_sink)(uint32_t);
static int ime_on, ime_choice=-1, ime_count;
static char ime_roman[128], ime_kana[512], ime_candidates[32][256];
static const struct {const char *rom,*kana;} kana_table[]={
 {"kya","きゃ"},{"kyu","きゅ"},{"kyo","きょ"},{"sha","しゃ"},{"shu","しゅ"},{"sho","しょ"},
 {"sya","しゃ"},{"syu","しゅ"},{"syo","しょ"},{"cha","ちゃ"},{"chu","ちゅ"},{"cho","ちょ"},
 {"tya","ちゃ"},{"tyu","ちゅ"},{"tyo","ちょ"},{"nya","にゃ"},{"nyu","にゅ"},{"nyo","にょ"},
 {"hya","ひゃ"},{"hyu","ひゅ"},{"hyo","ひょ"},{"mya","みゃ"},{"myu","みゅ"},{"myo","みょ"},
 {"rya","りゃ"},{"ryu","りゅ"},{"ryo","りょ"},{"gya","ぎゃ"},{"gyu","ぎゅ"},{"gyo","ぎょ"},
 {"ja","じゃ"},{"ju","じゅ"},{"jo","じょ"},{"jya","じゃ"},{"jyu","じゅ"},{"jyo","じょ"},
 {"bya","びゃ"},{"byu","びゅ"},{"byo","びょ"},{"pya","ぴゃ"},{"pyu","ぴゅ"},{"pyo","ぴょ"},
 {"shi","し"},{"chi","ち"},{"tsu","つ"},{"fu","ふ"},{"ji","じ"},{"dzu","づ"},{"dji","ぢ"},
 {"xa","ぁ"},{"xi","ぃ"},{"xu","ぅ"},{"xe","ぇ"},{"xo","ぉ"},{"xtsu","っ"},
 {"la","ぁ"},{"li","ぃ"},{"lu","ぅ"},{"le","ぇ"},{"lo","ぉ"},{"ltu","っ"},{"xtu","っ"},
 {"ka","か"},{"ki","き"},{"ku","く"},{"ke","け"},{"ko","こ"},
 {"sa","さ"},{"si","し"},{"su","す"},{"se","せ"},{"so","そ"},
 {"ta","た"},{"ti","ち"},{"tu","つ"},{"te","て"},{"to","と"},
 {"na","な"},{"ni","に"},{"nu","ぬ"},{"ne","ね"},{"no","の"},
 {"ha","は"},{"hi","ひ"},{"hu","ふ"},{"he","へ"},{"ho","ほ"},
 {"ma","ま"},{"mi","み"},{"mu","む"},{"me","め"},{"mo","も"},
 {"ya","や"},{"yu","ゆ"},{"yo","よ"},{"ra","ら"},{"ri","り"},{"ru","る"},{"re","れ"},{"ro","ろ"},
 {"wa","わ"},{"wo","を"},{"ga","が"},{"gi","ぎ"},{"gu","ぐ"},{"ge","げ"},{"go","ご"},
 {"za","ざ"},{"zi","じ"},{"zu","ず"},{"ze","ぜ"},{"zo","ぞ"},
 {"da","だ"},{"di","ぢ"},{"du","づ"},{"de","で"},{"do","ど"},
 {"ba","ば"},{"bi","び"},{"bu","ぶ"},{"be","べ"},{"bo","ぼ"},
 {"pa","ぱ"},{"pi","ぴ"},{"pu","ぷ"},{"pe","ぺ"},{"po","ぽ"},
 {"a","あ"},{"i","い"},{"u","う"},{"e","え"},{"o","お"}
};
static void ime_reset(void) {
 ime_roman[0]=ime_kana[0]=0;ime_choice=-1;ime_count=0;
}
static void ime_compose(int final) {
 const char *p=ime_roman;size_t used=0;ime_kana[0]=0;
 while(*p&&used<sizeof ime_kana-8) {
  const char *out=NULL;size_t take=0;
  if(p[0]==p[1]&&strchr("kstpgzdbhrfm",p[0])) {out="っ";take=1;}
  else if(p[0]=='n'&&(p[1]=='\''||p[1]=='n')) {out="ん";take=p[1]=='\''?2:1;}
  else if(p[0]=='n'&&((p[1]&&!strchr("aiueoy",p[1]))||(!p[1]&&final))) {out="ん";take=1;}
  else for(size_t i=0;i<sizeof kana_table/sizeof kana_table[0];i++) {
   size_t n=strlen(kana_table[i].rom);
   if(n>take&&!strncmp(p,kana_table[i].rom,n)) {out=kana_table[i].kana;take=n;}
  }
  if(out) {
   size_t n=strlen(out);memcpy(ime_kana+used,out,n);used+=n;p+=take;
  } else {ime_kana[used++]=*p++;}
 }
 ime_kana[used]=0;
}
static void ime_lookup(void) {
 ime_compose(1);ime_count=0;ime_choice=-1;
 FILE *f=fopen(RP_SKK_PATH,"r");
 if(!f) return;
 char *line=NULL;size_t cap=0;
 while(getline(&line,&cap,f)>=0) {
  char *space=strchr(line,' ');
  if(!space||line[0]==';') continue;
  *space=0;
  if(strcmp(line,ime_kana)) continue;
  char *p=space+1;
  while(*p&&ime_count<32) {
   while(*p==' '||*p=='/') p++;
   char *end=p;
   while(*end&&*end!='/'&&*end!='\n'&&*end!=';') end++;
   size_t n=(size_t)(end-p);
   if(n&&n<sizeof ime_candidates[0]&&*p!='('&&*p!='['&&*p!=']') {
    memcpy(ime_candidates[ime_count],p,n);ime_candidates[ime_count][n]=0;ime_count++;
   }
   if(*end==';') {while(*end&&*end!='/') end++;}
   if(end==p||!*end||*end=='\n') break;
   p=end+1;
  }
  break;
 }
 free(line);fclose(f);
 if(ime_count) ime_choice=0;
}
static const char *ime_display(void) {
 return ime_choice>=0?ime_candidates[ime_choice]:ime_kana;
}
static void ime_commit(void) {
 const char *p=ime_display();
 while(*p) {
  uint32_t cp=utf8_next(&p);
  if(ime_sink) ime_sink(cp); else vterm_keyboard_unichar(vt,cp,VTERM_MOD_NONE);
 }
 ime_reset();
}
/* Returns 1 when the key was consumed. */
static int ime_input(unsigned code,int value,char ch,int ctrl,int alt) {
 if(value!=1&&value!=2) return 0;
 if(code==KEY_SPACE&&ctrl&&!alt) {
  if(ime_on&&ime_roman[0]) ime_commit();
  ime_on=!ime_on;ime_reset();return 1;
 }
 if(!ime_on||ctrl||alt) {
  if(ime_on&&ime_roman[0]&&(ctrl||alt)) ime_commit();
  return 0;
 }
 if(code==KEY_ESC&&ime_roman[0]) {ime_reset();return 1;}
 if(code==KEY_BACKSPACE&&ime_roman[0]) {
  if(ime_choice>=0) ime_choice=-1;
  else ime_roman[strlen(ime_roman)-1]=0;
  ime_compose(0);return 1;
 }
 if(code==KEY_SPACE&&ime_roman[0]) {
  if(ime_choice>=0&&ime_count) ime_choice=(ime_choice+1)%ime_count;
  else ime_lookup();
  return 1;
 }
 if((code==KEY_ENTER||code==KEY_KPENTER)&&ime_roman[0]) {ime_commit();return 1;}
 if(ch>='a'&&ch<='z') {
  if(ime_choice>=0) ime_commit();
  size_t n=strlen(ime_roman);
  if(n+1<sizeof ime_roman) {ime_roman[n]=ch;ime_roman[n+1]=0;ime_compose(0);}
  return 1;
 }
 if(ime_roman[0]) ime_commit();
 return 0;
}
