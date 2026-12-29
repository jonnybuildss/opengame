#include "building_render.h"

/* Rotate an axis-aligned box around the block centre by quarter turns. */
static void rbox(ClMesh *m, int rot, float x0, float y0, float z0,
                 float x1, float y1, float z1, uint8_t mat, uint8_t tint) {
    rot &= 3;
    float ax0 = x0, ax1 = x1, az0 = z0, az1 = z1;
    if (rot == 1) { ax0 = z0; ax1 = z1; az0 = 1 - x1; az1 = 1 - x0; }
    else if (rot == 2) { ax0 = 1 - x1; ax1 = 1 - x0; az0 = 1 - z1; az1 = 1 - z0; }
    else if (rot == 3) { ax0 = 1 - z1; ax1 = 1 - z0; az0 = x0; az1 = x1; }
    cl_mesh_box(m, ax0, y0, az0, ax1, y1, az1, mat, tint, 63);
}

void og_build_block_mesh(ClMesh *m, int kind, uint16_t meta,
                         float x, float y, float z, unsigned face_mask) {
    if (!m || kind <= 0 || kind >= OG_BLK_COUNT) return;
    int rot = meta & 3;
    uint8_t mat = og_build_block_material(kind);
    switch (kind) {
    case OG_BLK_FLOOR:
    case OG_BLK_WALL:
    case OG_BLK_ROOF:
    case OG_BLK_PATH:
        cl_mesh_box(m, x, y, z, x + 1, y + 1, z + 1, mat, 128,
                    face_mask ? face_mask : 63);
        if (kind == OG_BLK_PATH) {
            /* Inset the walking surface slightly so paths read as paving. */
            cl_mesh_box(m, x + .06f, y + .96f, z + .06f, x + .94f, y + 1.0f, z + .94f,
                        mat, 118, 2);
        }
        return;
    case OG_BLK_STAIRS: {
        uint8_t wood = OG_MAT_WOOD;
        rbox(m, rot, x, y, z, x + 1, y + .33f, z + 1, wood, 122);
        rbox(m, rot, x, y, z, x + 1, y + .66f, z + .66f, wood, 132);
        rbox(m, rot, x, y, z, x + 1, y + 1.0f, z + .33f, wood, 142);
        return;
    }
    case OG_BLK_FENCE: {
        uint8_t wood = OG_MAT_WOOD;
        unsigned conn = (meta & OG_BLK_META_CONN_MASK) >> OG_BLK_META_CONN_SHIFT;
        rbox(m, 0, x + .38f, y, z + .38f, x + .62f, y + 1, z + .62f, wood, 110);
        if (conn & 1u) rbox(m, 0, x + .43f, y + .38f, z + .43f, x + 1, y + .52f, z + .57f, wood, 132);
        if (conn & 1u) rbox(m, 0, x + .43f, y + .72f, z + .43f, x + 1, y + .86f, z + .57f, wood, 132);
        if (conn & 2u) rbox(m, 0, x, y + .38f, z + .43f, x + .57f, y + .52f, z + .57f, wood, 132);
        if (conn & 2u) rbox(m, 0, x, y + .72f, z + .43f, x + .57f, y + .86f, z + .57f, wood, 132);
        if (conn & 4u) rbox(m, 0, x + .43f, y + .38f, z + .43f, x + .57f, y + .52f, z + 1, wood, 132);
        if (conn & 4u) rbox(m, 0, x + .43f, y + .72f, z + .43f, x + .57f, y + .86f, z + 1, wood, 132);
        if (conn & 8u) rbox(m, 0, x + .43f, y + .38f, z, x + .57f, y + .52f, z + .57f, wood, 132);
        if (conn & 8u) rbox(m, 0, x + .43f, y + .72f, z, x + .57f, y + .86f, z + .57f, wood, 132);
        if (!conn) rbox(m, 0, x + .2f, y + .75f, z + .43f, x + .8f, y + .85f, z + .57f, wood, 122);
        return;
    }
    case OG_BLK_DOOR: {
        bool open = og_build_meta_open(meta);
        if (open) {
            rbox(m, rot, x + .04f, y, z + .04f, x + .16f, y + 2.0f, z + .96f,
                 OG_MAT_WOOD, 138);
        } else {
            rbox(m, rot, x + .42f, y, z + .04f, x + .58f, y + 2.0f, z + .96f,
                 OG_MAT_WOOD, 132);
            rbox(m, rot, x + .34f, y + .55f, z + .04f, x + .66f, y + 1.0f, z + .10f,
                 OG_MAT_CRYSTAL, 150);
        }
        return;
    }
    case OG_BLK_WINDOW: {
        rbox(m, rot, x + .1f, y + .1f, z + .1f, x + .9f, y + .9f, z + .9f,
             CL_GLASS_BLUE, 190);
        rbox(m, rot, x + .04f, y + .9f, z + .04f, x + .96f, y + .98f, z + .96f,
             OG_MAT_WOOD, 126);
        rbox(m, rot, x + .04f, y + .02f, z + .04f, x + .96f, y + .1f, z + .96f,
             OG_MAT_WOOD, 112);
        rbox(m, rot, x + .44f, y, z + .04f, x + .56f, y + 1.0f, z + .96f,
             OG_MAT_WOOD, 126);
        rbox(m, rot, x + .04f, y, z + .44f, x + .96f, y + 1.0f, z + .56f,
             OG_MAT_WOOD, 126);
        return;
    }
    case OG_BLK_FURNITURE: {
        rbox(m, rot, x + .1f, y, z + .15f, x + .9f, y + .45f, z + .85f, OG_MAT_CLOTH, 124);
        rbox(m, rot, x + .1f, y + .45f, z + .1f, x + .9f, y + 1.0f, z + .3f, OG_MAT_CLOTH, 140);
        return;
    }
    case OG_BLK_TABLE: {
        rbox(m, rot, x + .05f, y + .7f, z + .05f, x + .95f, y + .82f, z + .95f, OG_MAT_WOOD, 136);
        rbox(m, rot, x + .1f, y, z + .1f, x + .2f, y + .7f, z + .2f, OG_MAT_WOOD, 108);
        rbox(m, rot, x + .8f, y, z + .8f, x + .9f, y + .7f, z + .9f, OG_MAT_WOOD, 108);
        rbox(m, rot, x + .8f, y, z + .1f, x + .9f, y + .7f, z + .2f, OG_MAT_WOOD, 108);
        rbox(m, rot, x + .1f, y, z + .8f, x + .2f, y + .7f, z + .9f, OG_MAT_WOOD, 108);
        return;
    }
    case OG_BLK_CHAIR: {
        rbox(m, rot, x + .2f, y + .42f, z + .2f, x + .8f, y + .52f, z + .8f, OG_MAT_WOOD, 126);
        rbox(m, rot, x + .2f, y + .52f, z + .12f, x + .8f, y + 1.0f, z + .26f, OG_MAT_WOOD, 142);
        rbox(m, rot, x + .22f, y, z + .22f, x + .32f, y + .42f, z + .32f, OG_MAT_WOOD, 106);
        rbox(m, rot, x + .68f, y, z + .68f, x + .78f, y + .42f, z + .78f, OG_MAT_WOOD, 106);
        return;
    }
    case OG_BLK_CHEST: {
        rbox(m, rot, x + .06f, y, z + .06f, x + .94f, y + .72f, z + .94f, OG_MAT_WOOD, 124);
        rbox(m, rot, x + .04f, y + .72f, z + .04f, x + .96f, y + .9f, z + .96f, OG_MAT_WOOD, 148);
        rbox(m, rot, x + .38f, y + .45f, z + .04f, x + .62f, y + .68f, z + .08f, OG_MAT_CRYSTAL, 160);
        return;
    }
    case OG_BLK_WORKBENCH: {
        rbox(m, rot, x + .02f, y + .78f, z + .02f, x + .98f, y + .94f, z + .98f, OG_MAT_WOOD, 142);
        rbox(m, rot, x + .05f, y, z + .05f, x + .2f, y + .78f, z + .2f, OG_MAT_WOOD, 106);
        rbox(m, rot, x + .8f, y, z + .8f, x + .95f, y + .78f, z + .95f, OG_MAT_WOOD, 106);
        rbox(m, rot, x + .8f, y, z + .05f, x + .95f, y + .78f, z + .2f, OG_MAT_WOOD, 106);
        rbox(m, rot, x + .05f, y, z + .8f, x + .2f, y + .78f, z + .95f, OG_MAT_WOOD, 106);
        rbox(m, rot, x + .25f, y + .94f, z + .35f, x + .42f, y + 1.02f, z + .65f, CL_METAL, 120);
        rbox(m, rot, x + .58f, y + .94f, z + .3f, x + .76f, y + 1.04f, z + .7f, OG_MAT_STONE, 120);
        return;
    }
    case OG_BLK_LIGHT: {
        rbox(m, rot, x + .42f, y, z + .42f, x + .58f, y + .75f, z + .58f, CL_METAL, 110);
        bool on = (meta & OG_BLK_META_ACTIVE) != 0;
        rbox(m, rot, x + .28f, y + .75f, z + .28f, x + .72f, y + .98f, z + .72f,
             on ? CL_LAMP : OG_MAT_CRYSTAL, on ? 180 : 120);
        return;
    }
    case OG_BLK_BED: {
        rbox(m, rot, x + .06f, y, z + .08f, x + .94f, y + .35f, z + .92f, OG_MAT_WOOD, 112);
        rbox(m, rot, x + .1f, y + .35f, z + .1f, x + .9f, y + .55f, z + .9f, OG_MAT_CLOTH, 155);
        rbox(m, rot, x + .1f, y + .55f, z + .1f, x + .9f, y + .63f, z + .38f, CL_WHITE, 170);
        rbox(m, rot, x + .1f, y + .55f, z + .38f, x + .9f, y + .61f, z + .9f, CL_RED, 135);
        rbox(m, rot, x + .06f, y, z + .02f, x + .94f, y + .95f, z + .1f, OG_MAT_WOOD, 126);
        return;
    }
    case OG_BLK_TRAPDOOR: {
        bool open = og_build_meta_open(meta);
        if (open) {
            rbox(m, rot, x + .04f, y, z + .08f, x + .16f, y + 1.0f, z + .92f,
                 OG_MAT_WOOD, 132);
        } else {
            rbox(m, rot, x + .04f, y + .78f, z + .04f, x + .96f, y + .9f, z + .96f,
                 OG_MAT_WOOD, 140);
            rbox(m, rot, x + .1f, y + .7f, z + .45f, x + .3f, y + .78f, z + .55f,
                 CL_METAL, 118);
        }
        return;
    }
    case OG_BLK_SWITCH: {
        rbox(m, rot, x + .3f, y, z + .3f, x + .7f, y + .25f, z + .7f, CL_METAL, 110);
        rbox(m, rot, x + .45f, y + .25f, z + .42f, x + .55f, y + .72f,
             z + .58f, (meta & OG_BLK_META_ACTIVE) ? OG_MAT_CRYSTAL : OG_MAT_STONE, 150);
        return;
    }
    case OG_BLK_LIFT: {
        rbox(m, rot, x + .04f, y + .0f, z + .04f, x + .96f, y + .18f, z + .96f, CL_METAL, 120);
        rbox(m, rot, x + .04f, y + .18f, z + .04f, x + .12f, y + 1.0f, z + .12f, CL_METAL, 100);
        rbox(m, rot, x + .88f, y + .18f, z + .88f, x + .96f, y + 1.0f, z + .96f, CL_METAL, 100);
        return;
    }
    case OG_BLK_MACHINE: {
        rbox(m, rot, x + .08f, y, z + .08f, x + .92f, y + .92f, z + .92f, CL_METAL, 118);
        rbox(m, rot, x + .26f, y + .2f, z + .02f, x + .74f, y + .68f, z + .08f,
             (meta & OG_BLK_META_ACTIVE) ? OG_MAT_CRYSTAL : OG_MAT_STONE, 150);
        rbox(m, rot, x + .12f, y + .92f, z + .32f, x + .3f, y + 1.05f, z + .68f, CL_DARK, 120);
        return;
    }
    case OG_BLK_CHASSIS: {
        rbox(m, rot, x + .05f, y + .25f, z + .15f, x + .95f, y + .5f, z + .85f, OG_MAT_WOOD, 126);
        if (meta & OG_BLK_META_ASSEMBLED) {
            rbox(m, rot, x + .15f, y + .5f, z + .2f, x + .85f, y + .75f, z + .8f, CL_METAL, 120);
            rbox(m, rot, x + .2f, y + .75f, z + .25f, x + .8f, y + .92f, z + .75f, CL_DARK, 130);
        }
        return;
    }
    case OG_BLK_WHEEL: {
        rbox(m, rot, x + .12f, y + .1f, z + .1f, x + .88f, y + .9f, z + .9f, CL_DARK, 90);
        rbox(m, rot, x + .35f, y + .32f, z + .32f, x + .65f, y + .68f, z + .68f, CL_METAL, 140);
        return;
    }
    case OG_BLK_MOTOR: {
        rbox(m, rot, x + .15f, y + .15f, z + .15f, x + .85f, y + .85f, z + .85f, CL_METAL, 118);
        rbox(m, rot, x + .35f, y + .85f, z + .35f, x + .65f, y + 1.0f, z + .65f, CL_DARK, 100);
        return;
    }
    case OG_BLK_SEAT: {
        rbox(m, rot, x + .2f, y + .3f, z + .2f, x + .8f, y + .5f, z + .8f, OG_MAT_CLOTH, 130);
        rbox(m, rot, x + .2f, y + .5f, z + .15f, x + .8f, y + .95f, z + .3f, OG_MAT_CLOTH, 145);
        return;
    }
    default:
        cl_mesh_box(m, x, y, z, x + 1, y + 1, z + 1, mat, 128,
                    face_mask ? face_mask : 63);
        return;
    }
}

static void ghost_flags(ClMesh *m) {
    if (!m) return;
    for (uint32_t i = 0; i < m->tri_count; i++)
        m->tris[i].flags |= CL_TRI_WATER | CL_TRI_DOUBLE | CL_TRI_DETAIL;
    cl_mesh_bounds(m);
}

void og_build_preview_mesh(ClMesh *m, int kind, uint16_t meta) {
    if (!m) return;
    cl_mesh_free(m);
    og_build_block_mesh(m, kind, meta, 0, 0, 0, 63);
    /* Mark every triangle translucent double-sided so the preview reads as a
     * see-through placement ghost. */
    ghost_flags(m);
}

void og_build_blueprint_mesh(ClMesh *m, const OgBuildBlueprint *bp, int rotation) {
    if (!m) return;
    cl_mesh_free(m);
    if (!bp || !bp->used) return;
    rotation &= 3;
    int count = bp->count <= OG_BLUEPRINT_BLOCKS ? bp->count : OG_BLUEPRINT_BLOCKS;
    for (int i = 0; i < count; i++) {
        if (bp->blocks[i].kind <= 0 || bp->blocks[i].kind >= OG_BLK_COUNT) continue;
        int dx = bp->blocks[i].dx, dz = bp->blocks[i].dz;
        int rx = dx, rz = dz;
        if (rotation == 1) { rx = dz; rz = -dx; }
        else if (rotation == 2) { rx = -dx; rz = -dz; }
        else if (rotation == 3) { rx = -dz; rz = dx; }
        uint16_t meta = bp->blocks[i].meta;
        if (rotation) {
            uint16_t conn = (uint16_t)((meta & OG_BLK_META_CONN_MASK) >> OG_BLK_META_CONN_SHIFT);
            uint16_t rot = (uint16_t)((meta + rotation) & OG_BLK_META_ROT_MASK);
            uint16_t nc = 0;
            for (int k = 0; k < 4; k++)
                if (conn & (1u << k)) nc |= (uint16_t)(1u << ((k + rotation) & 3));
            meta = (uint16_t)((meta & ~(OG_BLK_META_ROT_MASK | OG_BLK_META_CONN_MASK)) |
                              rot | (nc << OG_BLK_META_CONN_SHIFT));
        }
        og_build_block_mesh(m, bp->blocks[i].kind, meta & OG_BLK_META_MAX,
                            (float)rx, (float)bp->blocks[i].dy, (float)rz, 63);
    }
    ghost_flags(m);
}
