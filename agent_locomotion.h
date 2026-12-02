// ============================================================================
//  cycle_agent_locomotion.h    (v2.1)
//  Cycle an agent clip and accumulate its locomotion forward, so each loop
//  carries on travelling instead of snapping back to the origin.
//
//  ALL LOGIC LIVES HERE. The companion cycle_agent_locomotion.vfl is only a
//  thin #include + call wrapper -- do not duplicate logic outside this header.
//
//      #include <cycle_agent_locomotion.h>
//      cycle_agent_locomotion(0, @primnum, chs("clip"), chf("speed"),
//                             chs("loco_joint"), chv("loco_mask"), @Time,
//                             chf("clipoffset"), chi("turn"));
//
//  LOOP-SEAM MATH (mirrors Houdini's own crowd code):
//    $HH/vex/include/locomotion.h  -> locomotion_computetransform() L1013
//                                  -> locomotion_wrapcliptime()     L249
//    $HH/vex/include/crowd_clips.h -> end_sample = loop[1] - 1/rate  L200
//  Looping clips store last frame == first frame: use it to MEASURE travel but
//  SKIP it when advancing time. period = L - 1/sample_rate, used for the loop
//  count, the wrapped time AND the per-loop delta -- for BOTH translation and
//  orientation, so neither pops back a frame at the seam.
//
//  REGIMES (auto-detected by the joint):
//    BAKED    (skinned joint e.g. "Hips"): pose moves the mesh -> add only the
//             per-loop accumulation (delta^n).
//    IN-PLACE ("__locomotion__"): pose stays put -> add within * delta^n.
//
//  turn = 0 : translation only (cheap; straight travel, agent keeps its facing)
//  turn = 1 : full transform -- accumulates ORIENT too, so turning/banked clips
//             follow their arc (fixes the "stays front-facing + feet slip").
// ============================================================================

#ifndef __cycle_agent_locomotion_h__
#define __cycle_agent_locomotion_h__

// translation row of a 4x4
vector cal_pos_(const matrix m) {
    return set(getcomp(m,3,0), getcomp(m,3,1), getcomp(m,3,2));
}

void cycle_agent_locomotion(
        const int    input;
        const int    prim;
        const string clip_in;
        const float  speed;
        const string loco_in;
        const vector mask;
        const float  now;
        const float  clipoffset;
        const int    turn)
{
    string loco = loco_in == "" ? "__locomotion__" : loco_in;

    string allclips[] = agentclipnames(input, prim);
    string clip = clip_in == "" ? (len(allclips) ? allclips[0] : "") : clip_in;

    int   ci = agentfindclip(input, prim, clip);
    float L  = agentcliplength(input, prim, ci);
    if (ci < 0 || L <= 0.0) { warning("clip '%s' not found on agent %d", clip, prim); return; }

    int loci = agentrigfind(input, prim, loco);
    if (loci < 0) { warning("loco joint '%s' not found on agent %d", loco, prim); return; }

    // loop range / period -- skip the duplicate last frame (Houdini crowd_clips.h:200)
    float start      = agentclipstarttime(input, prim, clip);
    float rate       = agentclipsamplerate(input, prim, ci);
    float dt         = rate > 0.0 ? 1.0/rate : L/100.0;
    float loop_len   = max(dt, L - dt);
    float end_sample = start + loop_len;          // last UNIQUE frame

    // elapsed -> loops + wrapped time (ONE consistent period -> no seam glitch)
    float elapsed  = now * speed + clipoffset;
    int   n        = int(floor(elapsed / loop_len));
    float lt       = elapsed - float(n) * loop_len;   // [0, loop_len)
    float sample_t = start + lt;                      // never the wrap frame

    // pose the agent at the wrapped time (force this clip as the sole layer)
    string names[]; append(names, clip);
    float  wts[];   append(wts, 1.0);
    float  tms[];   append(tms, sample_t);
    setagentclipnames  (input, prim, names);
    setagentclipweights(input, prim, wts);
    setagentcliptimes  (input, prim, tms);

    int inplace = (loco == "__locomotion__");

    // sample the locomotion joint at start / current / loop-end (all pre-wrap)
    matrix Sstart = agentclipsampleworld(input, prim, ci, start,      loci);
    matrix Scur   = agentclipsampleworld(input, prim, ci, sample_t,   loci);
    matrix Send   = agentclipsampleworld(input, prim, ci, end_sample, loci);

    // ------------------------------------------------------------------ //
    //  turn = 0 : translation-only (cheap, proven path)                  //
    // ------------------------------------------------------------------ //
    if (!turn)
    {
        vector p0 = cal_pos_(Sstart);
        vector pC = cal_pos_(Scur);
        vector pE = cal_pos_(Send);

        vector D      = (pE - p0) * mask;     // per-loop travel
        vector within = (pC - p0) * mask;     // travel so far this loop
        vector local_off = inplace ? (float(n) * D + within) : (float(n) * D);

        matrix  xf  = primintrinsic(input, "packedfulltransform", prim);
        matrix3 rot = matrix3(xf);
        vector  world_off = local_off * rot;

        int    pt = primpoint(input, prim, 0);
        vector P  = point(input, "P", pt);
        setpointattrib(input, "P", pt, P + world_off, "set");
        return;
    }

    // ------------------------------------------------------------------ //
    //  turn = 1 : full transform -- accumulate rotation + translation     //
    //  (mirrors locomotion_computetransform; end_sample fixes orient too) //
    // ------------------------------------------------------------------ //
    int pt = primpoint(input, prim, 0);

    // FULL-MATRIX locomotion accumulation (rotation + translation together) --
    // mirrors locomotion_computetransform(). The per-loop transform is carried
    // as a matrix so translation rides inside the accumulated rotation (the
    // path curves), and orientation accumulates with it. (The previous
    // velocity-yaw approach handled translation and rotation separately, which
    // is why turning clips didn't curve / didn't displace correctly.)
    matrix Sinv   = invert(Sstart);
    matrix within = Scur * Sinv;          // identity at loop start, == delta at end
    matrix delta  = Send * Sinv;          // per-loop full transform (rot + trans)

    matrix accum = ident();
    for (int k = 0; k < n; ++k)           // delta^n
        accum *= delta;
    matrix loco_xf = within * accum;       // accumulated locomotion (rot + trans)

    // mask the locomotion translation (keep rotation); loco_mask {1,1,1} = no-op
    vector loco_t = cal_pos_(loco_xf) * mask;
    setcomp(loco_xf, loco_t.x, 3,0);
    setcomp(loco_xf, loco_t.y, 3,1);
    setcomp(loco_xf, loco_t.z, 3,2);

    // apply on the point:  full_new = loco_xf * full_old  ->  P (+ orient)
    matrix base_full = primintrinsic(input, "packedfulltransform", prim);
    matrix new_full  = loco_xf * base_full;

    vector newP = cal_pos_(new_full);
    vector oldP = point(input, "P", pt);
    setpointattrib(input, "P", pt, newP, "set");

    // ORIENT: rotate the agent by the ACCUMULATED TURN (matrix3(loco_xf) is the
    // rotation relative to the start pose). Agents read a point quaternion
    // "orient"; create it as a quaternion if absent (these agents have none ->
    // front-facing). If it already exists, compose the turn onto it.
    matrix3 rot3 = matrix3(loco_xf);
    float   sc   = pow(max(1e-8, abs(determinant(rot3))), 1.0/3.0);  // strip uniform scale
    rot3 *= 1.0 / sc;
    vector4 qturn = quaternion(rot3);
    int hasorient = haspointattrib(input, "orient");
    if (hasorient)
        setpointattrib(input, "orient", pt,
                       qmultiply(qturn, point(input, "orient", pt)), "set");
    else {
        setpointattrib(input, "orient", pt, qturn, "set");
        setattribtypeinfo(input, "point", "orient", "quaternion");
    }

    // --- debug (inspect on the agent primitives in the spreadsheet) ---
    setprimattrib(input, "dbg_n",        prim, n,           "set");
    setprimattrib(input, "dbg_woff",     prim, newP - oldP, "set");
    setprimattrib(input, "dbg_hasorient",prim, hasorient,   "set");
}

#endif // __cycle_agent_locomotion_h__
