// Input is one onset strength every 5 ms. A single autocorrelation peak can
// follow a syncopated kick or snare instead of the quarter-note pulse. Score
// fractional lags across several repetitions of the bar, then use longer
// intervals to refine the phase slope without quantizing to the 5 ms hop.
static double tempo_correlation(const float *x,int n,int lag) {
    double xy=0,xx=0,yy=0;
    for (int i=0;i<n-lag;i++) {
        float a=x[i],b=x[i+lag];
        xy+=a*b; xx+=a*a; yy+=b*b;
    }
    return xx*yy > 1e-16 ? xy/sqrt(xx*yy) : 0;
}

static double tempo_at(const float *acf,double lag) {
    int i=(int)lag;
    return acf[i]+(lag-i)*(acf[i+1]-acf[i]);
}

// A loud backbeat can win the bar score at half speed. Check the intervening
// beats AND the offbeats of the faster grid. A slow track with ordinary eighth
// notes has the former but not the latter. Subtract nearby off-grid energy
// so sustained sounds and broadband noise don't vote for either pulse.
static bool tempo_faster_grid(const float *acf,int limit,double period) {
    double bpm=12000/period;
    if (bpm>100.05 || limit<800) return false; // Need at least eight seconds.
    double whole=0,half=0,off=0;
    int nw=0,nh=0,no=0,peaks=0;
    for (int i=1;i<=8;i++) {
        double lag=period*i/4;
        if (lag+7>=limit) break;
        double background=.5*(tempo_at(acf,lag-7)+tempo_at(acf,lag+7));
        double peak=fmax(0,tempo_at(acf,lag)-fmax(0,background));
        if (i%4==0) { whole+=peak; nw++; }
        else if (i%2==0) { half+=peak; nh++; }
        else { off+=peak; no++; peaks+=peak>.05; }
    }
    if (!nw || !nh || !no || peaks<2) return false;
    // Demand stronger evidence as the alternative approaches 200 BPM,
    // where ordinary syncopation at 90–100 is much more common.
    double fast=fmin(1,fmax(0,(bpm-75)/15));
    double reference=whole/nw;
    return half/nh > fmax(.055,reference*(.35+.45*fast)) &&
           off/no > fmax(.05,reference*(.22+.23*fast));
}

static float estimate_tempo(const float *onsets,int n) {
    if (n<800) return 0;
    float *x=calloc(n,sizeof *x);
    if (!x) return 0;
    // Suppress sustained energy and smooth isolated attacks over 25 ms.
    double sum=0,mean=0;
    for (int i=0;i<15;i++) sum+=onsets[i];
    for (int i=0;i<n;i++) {
        if (i+15<n) sum+=onsets[i+15];
        if (i>15) sum-=onsets[i-16];
        float v=fmaxf(0,onsets[i]-sum/31.0);
        x[i]+=v;
        if (i>0) x[i-1]+=.65f*v;
        if (i+1<n) x[i+1]+=.65f*v;
        if (i>1) x[i-2]+=.25f*v;
        if (i+2<n) x[i+2]+=.25f*v;
        mean+=2.8*v;
    }
    mean/=n;
    if (mean<1e-6) {free(x);return 0;}
    for (int i=0;i<n;i++) x[i]=fminf(x[i],72*mean)-mean;
    enum { MAX_LAG=1602 };
    float acf[MAX_LAG+1]={0};
    int limit=n/2 < MAX_LAG ? n/2 : MAX_LAG;
    for (int lag=22;lag<=limit;lag++) acf[lag]=tempo_correlation(x,n,lag);
    static const int beats[]={1,2,3,4,6,8};
    static const float weights[]={1,.8,.45,.85,.42,.6};
    double best=0,period=0;
    for (int step=480;step<=1600;step++) {
        double p=step*.125,score=0,total=0;
        for (int j=0;j<6;j++) {
            double lag=p*beats[j];
            if (lag>=limit) break;
            score+=weights[j]*tempo_at(acf,lag);
            total+=weights[j];
        }
        // Prefer the shorter period when two integer multiples are equally
        // plausible. A slower pattern with stronger beats can still win.
        score=score/total*(1+.21*(200-p)/140);
        if (p<80 && acf[(int)round(p*2)]>1.2*acf[(int)round(p)]) score*=.75;
        if (score>best) {best=score;period=p;}
    }
    if (best<.08) {free(x);return 0;}
    for (int span=4;span<=64 && period*span<n*.6;span*=2) {
        int center=(int)round(period*span);
        int peak=center;
        double vals[11],strongest=-1;
        for(int i=-5;i<=5;i++) {
            vals[5+i]=tempo_correlation(x,n,center+i);
            if (vals[5+i]>strongest) {strongest=vals[5+i];peak=center+i;}
        }
        int idx=5+peak-center;
        if (strongest<.08 || idx==0 || idx==10) continue;
        double left=vals[idx-1],right=vals[idx+1],den=2*strongest-left-right;
        period=(peak+(den>1e-8 ? .5*(right-left)/den : 0))/span;
    }
    free(x);
    if (tempo_faster_grid(acf,limit,period)) period*=.5;
    double bpm=12000.0/period;
    if (bpm<59.9 || bpm>200.1) return 0;
    if (fabs(bpm-round(bpm))<.035) bpm=round(bpm);
    return (float)(round(bpm*100.0)/100.0);
}
