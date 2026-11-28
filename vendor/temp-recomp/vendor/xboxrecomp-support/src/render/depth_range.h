#ifndef RECOMP_DEPTH_RANGE_H
#define RECOMP_DEPTH_RANGE_H
#include <stdint.h>
#include <math.h>
/* Explicit depth-domain policy. Nonfinite/reversed enabled ranges reject
 * samples; they are legal state, rather than API errors. No source bitfields. */
typedef struct {
    float minimum,maximum;
    uint32_t enabled,clamp,reject_triangles,test_negative_eye,reciprocal_depth;
} RecompDepthRange;
enum RecompDepthRangePolicy {RECOMP_RANGE_REJECT_TRIANGLES=1,RECOMP_RANGE_CLAMP=2,RECOMP_RANGE_NEGATIVE_EYE=4};
static inline int recomp_depth_range_policy(RecompDepthRange *r,uint32_t policy) {
    if(!r || policy>7)return 0;
    r->reject_triangles=!!(policy&RECOMP_RANGE_REJECT_TRIANGLES);
    r->clamp=!!(policy&RECOMP_RANGE_CLAMP);
    r->test_negative_eye=!!(policy&RECOMP_RANGE_NEGATIVE_EYE);return 1;
}
static inline int recomp_depth_range_valid(const RecompDepthRange *r) {
    return r && r->enabled<=1 && r->clamp<=1 && r->reject_triangles<=1 &&
           r->test_negative_eye<=1 && r->reciprocal_depth<=1;
}
static inline int recomp_depth_range_sample(const RecompDepthRange *r,float *value) {
    if(!r || !value || !recomp_depth_range_valid(r))return 0;
    if(!r->enabled)return 1;
    if(!isfinite(*value) || !isfinite(r->minimum) || !isfinite(r->maximum) || r->minimum>r->maximum)return 0;
    if(!r->clamp)return *value>=r->minimum && *value<=r->maximum;
    *value=fminf(r->maximum,fmaxf(r->minimum,*value));return 1;
}
static inline int recomp_depth_range_triangle(const RecompDepthRange *r,const float a[4],const float b[4],const float c[4]) {
    if(!r || !a || !b || !c || !recomp_depth_range_valid(r))return 0;
    if(!r->enabled || !r->reject_triangles)return 1;
    if(!r->test_negative_eye && (a[3]<0 || b[3]<0 || c[3]<0))return 1;
    return !((a[2]<r->minimum && b[2]<r->minimum && c[2]<r->minimum) ||
             (a[2]>r->maximum && b[2]>r->maximum && c[2]>r->maximum));
}
#endif
