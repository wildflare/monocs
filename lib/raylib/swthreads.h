// 3D の面（奥行きを比べながら塗る三角形・四角形）を、ためておいて 3 コアで塗る。rlsw.h の中で読み込む
//
// ためるのは、頂点（かける前の座標・色・テクスチャの位置）と、そのときの行列の番号だけ。塗るとき（sw_batch_flush）は
//   1. 64 面ずつ分けて、行列をかけ、裏向きを捨て、画面の外を切り取り、画面の座標にする
//   2. 画面を横長の帯に分け、帯ごとに 1 つのコアが、全部の面を元の順番で、その帯の行だけ塗る
// 同じ点を塗るのはいつも 1 つのコアで、順番も計算も 1 つずつ塗るときと同じなので、絵は 1 点も変わらない。
// 線・2D の図形・文字は今までどおりすぐ塗る（その前に、たまっているものを塗る）。絵やテクスチャの中身に触る関数も同じ
// （rlsw.h の sw_batch_flush）。塗り方の設定（SwKey）が前と違う面が来たときも、前の設定で塗ってからためる。

#define SW_BATCH_PRIMS 2048
#define SW_BATCH_MATRICES 256
#define SW_BATCH_PART 64                    // 1 で、1 度に受け持つ面の数
#define SW_BATCH_BANDS 12
#define SW_BATCH_MIN_WORK 20000             // 塗る量（だいたいの点の数）がこれより少なければ、1 コアで

typedef struct {                            // 塗り方の設定（ためている間は同じ）。すき間なし: memcmp で比べる
    void *texture, *color, *depth;
    sw_blend_f blendFunc;
    uint32_t userState, rasterState, blendFlags, cullFace;
    float vp[4], clip[4];
} SwKey;

typedef struct { int16_t y0, y1; uint16_t first; uint8_t n, state; } SwItem;     // 画面の座標になった面（first から n 頂点の扇形）

static struct {
    bool recording;
    int prims, vertices, matrices;
    int corner;                             // 今の面の、ためた頂点の数
    int corners;                            // 1 面の頂点の数
    SwKey key;
    sw_vertex_t vertex[SW_BATCH_PRIMS*4];
    struct { uint16_t first; uint8_t n, matrix; } prim[SW_BATCH_PRIMS];
    sw_matrix_t matrix[SW_BATCH_MATRICES];
    struct {
        int items;
        float work;
        bool hasRect;
        SwItem item[SW_BATCH_PART];
        sw_vertex_t vertex[SW_BATCH_PART*SW_MAX_CLIPPED_POLYGON_VERTICES];
    } part[SW_BATCH_PRIMS/SW_BATCH_PART];
} *SW_BATCH;

static void sw_key_get(SwKey *k)
{
    *k = (SwKey){ RLSW.boundTexture, RLSW.colorBuffer, RLSW.depthBuffer, RLSW.blendFunc,
        RLSW.userState, RLSW.rasterState, RLSW.blendFlags, RLSW.cullFace,
        { RLSW.vpCenter[0], RLSW.vpCenter[1], RLSW.vpHalf[0], RLSW.vpHalf[1] },
        { RLSW.scClipMin[0], RLSW.scClipMin[1], RLSW.scClipMax[0], RLSW.scClipMax[1] } };
}

static void sw_key_set(const SwKey *k)
{
    RLSW.boundTexture = k->texture, RLSW.colorBuffer = k->color, RLSW.depthBuffer = k->depth, RLSW.blendFunc = k->blendFunc;
    RLSW.userState = k->userState, RLSW.rasterState = k->rasterState, RLSW.blendFlags = k->blendFlags, RLSW.cullFace = k->cullFace;
    for (int i = 0; i < 2; i++)
    {
        RLSW.vpCenter[i] = k->vp[i], RLSW.vpHalf[i] = k->vp[2 + i];
        RLSW.scClipMin[i] = k->clip[i], RLSW.scClipMax[i] = k->clip[2 + i];
    }
}

static bool sw_batch_is_rect(const sw_vertex_t *v)      // sw_quad_is_axis_aligned と同じ
{
    for (int i = 0; i < 4; i++) if (v[i].position[3] != 1.0f) return false;
    for (int i = 0; i < 4; i++)
    {
        const float *a = v[i].position, *b = v[(i + 1)%4].position;
        if (!((fabsf(b[1] - a[1]) < 0.5f) || (fabsf(b[0] - a[0]) < 0.5f))) return false;
    }
    return true;
}

// 面を画面の座標にする（sw_immediate_push_vertex・sw_triangle_render・sw_quad_render の前の半分と同じ計算）
static void sw_batch_prepare(int p)
{
    int used = 0, last = (p + 1)*SW_BATCH_PART;
    SW_BATCH->part[p].items = 0;
    SW_BATCH->part[p].work = 0;
    SW_BATCH->part[p].hasRect = false;
    if (last > SW_BATCH->prims) last = SW_BATCH->prims;
    for (int i = p*SW_BATCH_PART; i < last; i++)
    {
        const sw_vertex_t *in = &SW_BATCH->vertex[SW_BATCH->prim[i].first];
        const float *m = SW_BATCH->matrix[SW_BATCH->prim[i].matrix];
        sw_vertex_t *v = &SW_BATCH->part[p].vertex[used];
        int n = SW_BATCH->prim[i].n;
        for (int j = 0; j < n; j++)
        {
            const float *position = in[j].position;
            v[j].position[0] = m[0]*position[0] + m[4]*position[1] + m[8]*position[2] + m[12]*position[3];
            v[j].position[1] = m[1]*position[0] + m[5]*position[1] + m[9]*position[2] + m[13]*position[3];
            v[j].position[2] = m[2]*position[0] + m[6]*position[1] + m[10]*position[2] + m[14]*position[3];
            v[j].position[3] = m[3]*position[0] + m[7]*position[1] + m[11]*position[2] + m[15]*position[3];
        }
        if (RLSW.userState & SW_STATE_CULL_FACE)
        {
            const float *p0 = v[0].position, *p1 = v[1].position, *p2 = v[2].position;
            const float sgnArea =
                p0[0]*(p1[1]*p2[3] - p2[1]*p1[3]) +
                p1[0]*(p2[1]*p0[3] - p0[1]*p2[3]) +
                p2[0]*(p0[1]*p1[3] - p1[1]*p0[3]);
            if (!((RLSW.cullFace == SW_FRONT)? (sgnArea < 0) : (sgnArea > 0))) continue;
        }

        uint32_t state = RLSW.rasterState;
        bool alpha = false, gradient = false;
        for (int j = 0; j < n; j++)
        {
            memcpy(v[j].color, in[j].color, 16);
            memcpy(v[j].texcoord, in[j].texcoord, 8);
            if (memcmp(in[j].color, in[0].color, 16) != 0)
                for (int c = 0; c < 4; c++) gradient |= (in[j].color[c] != in[0].color[c]);
            alpha |= (in[j].color[3] < 1.0f);
        }
        if (state & SW_STATE_BLEND)
        {
            if (RLSW.blendFlags & SW_BLEND_FLAG_NOOP) state &= ~SW_STATE_BLEND;
            else if ((RLSW.blendFlags & SW_BLEND_FLAG_NEEDS_ALPHA) && !alpha)
            {
                if (!(state & SW_STATE_TEXTURE_2D) || (RLSW.boundTexture->alpha == SW_PIXEL_ALPHA_NONE)) state &= ~SW_STATE_BLEND;
            }
        }
        if (gradient) state |= SW_STATE_COLOR_INTERP;

        bool quad = (n == 4);
        if (!sw_polygon_clip(v, &n)) continue;
        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        for (int j = 0; j < n; j++)
        {
            const float wRcp = sw_rcp(v[j].position[3]);
            v[j].position[0] *= wRcp;
            v[j].position[1] *= wRcp;
            v[j].position[2] *= wRcp;
            v[j].position[3] = wRcp;
            v[j].texcoord[0] *= wRcp;
            v[j].texcoord[1] *= wRcp;
            for (int c = 0; c < 4; c++) v[j].color[c] *= wRcp;
            sw_project_ndc_to_screen(v[j].position);
            float x = v[j].position[0], y = v[j].position[1];
            x0 = (x < x0)? x : x0, x1 = (x > x1)? x : x1, y0 = (y < y0)? y : y0, y1 = (y > y1)? y : y1;
        }
        bool rect = quad && (n == 4) && sw_batch_is_rect(v);
        if (!rect && ((int)y0 == (int)y1)) continue;        // どの行の真ん中も通らない
        SwItem *item = &SW_BATCH->part[p].item[SW_BATCH->part[p].items++];
        *item = (SwItem){ (int16_t)y0, (int16_t)y1, (uint16_t)used, (uint8_t)(rect? 0 : n), (uint8_t)(state & SW_RASTER_TRIANGLE_STATE_MASK) };
        SW_BATCH->part[p].hasRect |= rect;
        SW_BATCH->part[p].work += 100 + (y1 - y0)*(x1 - x0 + 16)*0.5f;
        used += n;
    }
}

static void sw_batch_fill(int parts, int yMin, int yMax)    // yMin <= y < yMax の行だけを塗る
{
    SW_BAND.min = yMin;
    SW_BAND.max = yMax;
    for (int p = 0; p < parts; p++)
    {
        const SwItem *e = SW_BATCH->part[p].item + SW_BATCH->part[p].items;
        for (const SwItem *i = SW_BATCH->part[p].item; i < e; i++)
        {
            if ((i->y1 < yMin) || (i->y0 >= yMax)) continue;
            const sw_vertex_t *v = &SW_BATCH->part[p].vertex[i->first];
            uint32_t state = i->state;
            if (i->n == 0) SW_RASTER_QUAD_TABLE[state & SW_RASTER_QUAD_STATE_MASK](&v[0], &v[1], &v[2], &v[3]);
            else for (int j = 0; j < i->n - 2; j++) SW_RASTER_TRIANGLE_TABLE[state](&v[0], &v[j + 1], &v[j + 2]);
        }
    }
    SW_BAND.min = 0;
    SW_BAND.max = INT32_MAX;
}

static void sw_batch_flush(void)            // たまっているものを塗る
{
    if (!SW_BATCH) return;
    if (!SW_BATCH->prims)
    {
        SW_BATCH->matrices = 0;
        return;
    }
    SwKey now;
    sw_key_get(&now);
    sw_key_set(&SW_BATCH->key);
    int parts = (SW_BATCH->prims + SW_BATCH_PART - 1)/SW_BATCH_PART;
#pragma omp parallel for schedule(dynamic, 1) if (parts > 2)
    for (int p = 0; p < parts; p++) sw_batch_prepare(p);

    float work = 0;
    bool hasRect = false;                   // 四角の塗り方は、帯に分けられるように作っていない
    for (int p = 0; p < parts; p++) work += SW_BATCH->part[p].work, hasRect |= SW_BATCH->part[p].hasRect;
    if (hasRect || (work < SW_BATCH_MIN_WORK)) sw_batch_fill(parts, 0, INT32_MAX);
    else
    {
        int h = RLSW.colorBuffer->height;
#pragma omp parallel for schedule(dynamic, 1)
        for (int b = 0; b < SW_BATCH_BANDS; b++) sw_batch_fill(parts, h*b/SW_BATCH_BANDS, h*(b + 1)/SW_BATCH_BANDS);
    }
    SW_BATCH->prims = SW_BATCH->vertices = SW_BATCH->matrices = 0;
    sw_key_set(&now);
}

static void sw_batch_matrix(void)           // 今の行列を覚える
{
    int m = SW_BATCH->matrices;
    if (m && (memcmp(SW_BATCH->matrix[m - 1], RLSW.matMVP, sizeof(sw_matrix_t)) == 0)) return;
    memcpy(SW_BATCH->matrix[m], RLSW.matMVP, sizeof(sw_matrix_t));
    SW_BATCH->matrices = m + 1;
}

static void sw_batch_begin(SWdraw mode)     // sw_immediate_begin の終わりで。ためるか、すぐ塗るか
{
    if (!(RLSW.rasterState & SW_STATE_DEPTH_TEST) || (RLSW.polyMode != SW_FILL) || ((mode != SW_TRIANGLES) && (mode != SW_QUADS)) ||
        (!SW_BATCH && !(SW_BATCH = SW_CALLOC(1, sizeof(*SW_BATCH)))))
    {
        sw_batch_flush();
        return;
    }
    SwKey key;
    sw_key_get(&key);
    if ((SW_BATCH->matrices == SW_BATCH_MATRICES) || (memcmp(&key, &SW_BATCH->key, sizeof(key)) != 0)) sw_batch_flush();
    SW_BATCH->key = key;
    sw_batch_matrix();
    SW_BATCH->recording = true;
    SW_BATCH->corner = 0;
    SW_BATCH->corners = (mode == SW_QUADS)? 4 : 3;
}

static SW_INLINE void sw_batch_vertex(const float *position)
{
    sw_vertex_t *v = &SW_BATCH->vertex[SW_BATCH->vertices + SW_BATCH->corner];
    memcpy(v->position, position, 16);
    memcpy(v->color, RLSW.primitive.color, 16);
    memcpy(v->texcoord, RLSW.primitive.texcoord, 8);
    if (++SW_BATCH->corner < SW_BATCH->corners) return;
    SW_BATCH->corner = 0;
    SW_BATCH->prim[SW_BATCH->prims].first = SW_BATCH->vertices;
    SW_BATCH->prim[SW_BATCH->prims].n = SW_BATCH->corners;
    SW_BATCH->prim[SW_BATCH->prims++].matrix = SW_BATCH->matrices - 1;
    SW_BATCH->vertices += SW_BATCH->corners;
    if (SW_BATCH->prims == SW_BATCH_PRIMS)
    {
        sw_batch_flush();
        sw_batch_matrix();
    }
}

static void sw_batch_free(void)
{
    SW_FREE(SW_BATCH);
    SW_BATCH = NULL;
}
