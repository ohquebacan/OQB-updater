// Included by system.c. Only CUST words 3..105 have a shared layout.
// Pin everything else, including the CUST revision, version and DVFS tables.
// To reproduce each digest, zero [offset+12, offset+424) in the release KIP.
enum { HOC_FIRST=3, HOC_END=106, HOC_BYTES=4*(HOC_END-HOC_FIRST) };
typedef struct {
    size_t size, offset;
    const char *name, *sha;
} HocLayout;
static const HocLayout layouts[] = {
    {428812,389444,"OpenPak 2.6.2","016664ad475cf6d31e9f24bc70a26b451e9c45bd61331e7f3d3341b32bc77d03"},
    {441636,402268,"OpenPak 2.6.1.3","2ee3c180211968a78e594a8cac9beaf67e210bfb4bec59c724c7800c580e76a0"},
    {353980,325900,"2.5.0","3113eb6c7507b73c5fec4dcd43c550144a466507bda021a92366e1cdf16d6bb0"},
    {353980,325900,"2.5.1","403dd6f2bee36012d726cda82c42b44c7a7b02a28f9569f4426aab81f7372dc6"},
    {415940,376572,"2.6.0-rel","fc5d224253068027132fd7f72bc687da7ad3364d5327b3367d3d235a2ee22788"},
    {428684,389316,"2.6.1","c4fb51f5e5764e19dd96a9f46b966c63ca28fee560d0215ce02dc9fcb1d2d2f1"},
    {428684,389316,"2.6.2","ff641571e396290a67ffbfa653906960ee39d5bea741f86171aabe2791620e1a"}
};

// Conservative import limits, not a stability test. Reject the entire set
// on an invalid index or inconsistent limits instead of clamping values.
static bool hoc_values(const uint8_t *cust) {
    int32_t v[HOC_END]={0};
    for(int i=HOC_FIRST;i<HOC_END;i++)v[i]=(int32_t)get32(cust+4*i);
    static const int timing_max[]={7,7,9,6,5,3,9,5};
    for(int i=11;i<=27;i++) {
        if(i==19) {
            if(v[i]<0 || v[i]>4000000)return false;
        } else if(v[i]<0 || v[i]>timing_max[(i-11)%9])return false;
    }
    for(int i=28;i<=35;i++)if(v[i]<0 || v[i]>64)return false;
    for(int i=55;i<HOC_END;i++)
        if(v[i] && v[i]!=2000 && (v[i]<400 || v[i]>1300))return false;
    static const int limits[][3]={
        {3,0,1},{4,1000000,1350000},{5,1600000,2400000},{6,0,4},
        {7,1600000,4000000},{8,500000,750000},{9,-10,10},{10,0,1200},
        {36,0,5},{37,600,1100},{38,800,1300},{39,0,1},{40,0,12},{41,0,12},
        {42,1,4},{43,450,1000},{44,450,1100},{45,800,1250},
        {46,1000000,3000000},{47,1000000,2400000},{48,1000000,3000000},
        {49,0,2},{50,500,1100},{51,0,4},{52,400,1000},{53,500,1200},{54,-200,200}
    };
    for(size_t i=0;i<sizeof(limits)/sizeof(*limits);i++) {
        int32_t x=v[limits[i][0]];
        if(x<limits[i][1] || x>limits[i][2])return false;
    }
    return (!v[10] || v[10]>=600) && v[37]<=v[38] && v[43]<=v[45] &&
           v[44]<=v[45] && v[52]<=v[53];
}

static bool hoc_layout(uint8_t *b,size_t n,const HocLayout *l) {
    if(n!=l->size)return false;
    uint8_t saved[HOC_BYTES], *settings=b+l->offset+4*HOC_FIRST;
    memcpy(saved,settings,HOC_BYTES);
    memset(settings,0,HOC_BYTES);
    bool ok=fingerprint(b,n,l->sha);
    memcpy(settings,saved,HOC_BYTES);
    return ok;
}

static bool hoc_scan(HocPreview *p,uint8_t settings[HOC_BYTES]) {
    memset(p,0,sizeof(*p));
    if(exists(HOC_ON))return false;
    const char *paths[]={"/switch/openpak/hoc-import.kip",hoc_files[1].live,hoc_files[1].original};
    for(unsigned i=0;i<3;i++)if(exists(paths[i])) { p->path=paths[i];break; }
    if(!p->path)return false;
    size_t n=0,m=0;
    uint8_t *src=read_file(p->path,&n,false);
    if(!src)return true;
    hash(p->digest,src,n);
    for(size_t i=0;i<sizeof(layouts)/sizeof(*layouts);i++) {
        const HocLayout *l=&layouts[i];
        if(!hoc_layout(src,n,l))continue;
        p->build=l->name;
        const uint8_t *cust=src+l->offset;
        if(!hoc_values(cust))break;
        uint8_t *base=read_file(hoc_files[0].asset,&m,true);
        if(base && m==layouts[0].size && fingerprint(base,m,HOC_SHA)) {
            for(int j=HOC_FIRST;j<HOC_END;j++) {
                if(get32(cust+4*j)==get32(base+layouts[0].offset+4*j))continue;
                if(j>=11 && j<=35)p->timing++;
                else if(j==36 || j==40 || j==41 || j==49 || j==51 || j==54)p->uv++;
                else if(j==4 || j==8 || j==9 || j==10 || j==37 || j==38 ||
                        (j>=43 && j<=45) || j==50 || j>=52)p->voltage++;
                else p->other++;
            }
            memcpy(settings,cust+4*HOC_FIRST,HOC_BYTES);
            p->valid=true;
        }
        free(base);
        break;
    }
    free(src);
    return true;
}

bool openpak_hoc_preview(HocPreview *p) {
    uint8_t settings[HOC_BYTES];
    return hoc_scan(p,settings);
}

// The journal binds both installed copies to the exact approved result.
// Independently pin immutable bytes even if the SD journal was edited.
static bool hoc_loader_matches(uint8_t *b,size_t n) {
    size_t len=0;
    uint8_t *record=read_file(exists(HOC_ADD)?HOC_ADD:HOC_ON,&len,false);
    bool ok=len==1 && fingerprint(b,n,HOC_SHA);
    if(len==33) {
        uint8_t digest[32];
        hash(digest,b,n);
        ok=!memcmp(record+1,digest,32) && hoc_layout(b,n,&layouts[0]) &&
           hoc_values(b+layouts[0].offset);
    }
    free(record);
    return ok;
}
