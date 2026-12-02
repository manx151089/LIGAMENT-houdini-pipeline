#include <crowd_locomotion_agent_cycle.h>
string clip = chs('clip');
float clipOffset = chf("clipoffset");
clip = s@state;
clipOffset = f@clipOffset;
cycle_agent_locomotion(0, @primnum, clip, chf("speed"),
                       chs("loco_joint"), chv("loco_mask"), chf('Time'),
                       clipOffset, chi("turn"));
