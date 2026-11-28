#ifndef RECOMP_SAMPLE_POLICY_H
#define RECOMP_SAMPLE_POLICY_H
#include <stdint.h>
/* Mask names physical sample layers; single-sample draws always use layer zero.
 * Corner placement applies only to the existing two-horizontal-sample layout. */
typedef struct {uint32_t sample_mask,first_sample_corner;} RecompSamplePolicy;
static inline int recomp_sample_policy_valid(const RecompSamplePolicy *p)
{return p && p->sample_mask<=65535 && p->first_sample_corner<=1;}
static inline unsigned recomp_sample_layers(const RecompSamplePolicy *p,unsigned samples)
{return samples==1?1u:(samples==2 || samples==4)?p->sample_mask&((1u<<samples)-1):0;}
static inline int recomp_sample_corner(const RecompSamplePolicy *p,unsigned sx,unsigned sy)
{return p->first_sample_corner && sx==2 && sy==1;}
#endif
