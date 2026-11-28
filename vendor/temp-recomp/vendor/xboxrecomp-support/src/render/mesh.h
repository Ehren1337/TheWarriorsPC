#ifndef RECOMP_MESH_H
#define RECOMP_MESH_H
#include <stdint.h>
/* Native draw ranges only. Buffers/materials are bound by their owner before
 * submission. No source GPU values, guest addresses, pointers or owned storage.
 * Indexed first is an index offset; otherwise it is a vertex offset. */
enum RecompMeshTopology {
    RECOMP_MESH_TRIANGLES=0, RECOMP_MESH_TRIANGLE_STRIP,
    RECOMP_MESH_LINES, RECOMP_MESH_LINE_STRIP, RECOMP_MESH_POINTS,
    RECOMP_MESH_LINES_ADJACENCY, RECOMP_MESH_LINE_STRIP_ADJACENCY,
    RECOMP_MESH_TRIANGLES_ADJACENCY, RECOMP_MESH_TRIANGLE_STRIP_ADJACENCY
};
typedef struct {
    uint32_t topology,indexed,count,first,instances,first_instance;
    int32_t base_vertex;
    uint32_t reserved;
} RecompMeshDraw;
static inline int recomp_mesh_valid(const RecompMeshDraw *m)
{
    return m && m->topology<=RECOMP_MESH_TRIANGLE_STRIP_ADJACENCY &&
        m->indexed<=1 && m->count && m->instances && !m->reserved &&
        (m->indexed || !m->base_vertex) &&
        (uint64_t)m->first+m->count<=0x100000000ull &&
        (uint64_t)m->first_instance+m->instances<=0x100000000ull;
}
#endif
