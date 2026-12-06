import re
p = r'C:\Users\ipiou\ZarqaaOS\third_party\mesa-genxml\generated\gen70_pack.h'
s = open(p, encoding='utf-8').read()
names = ['3DSTATE_URB_VS','3DSTATE_SF','3DSTATE_WM','3DSTATE_CLIP',
         '3DSTATE_DEPTH_BUFFER','3DSTATE_VERTEX_BUFFERS','3DSTATE_VERTEX_ELEMENTS',
         '3DPRIMITIVE','SF_CLIP_VIEWPORT','SCISSOR_RECT','3DSTATE_CC_STATE_POINTERS',
         '3DSTATE_BLEND_STATE_POINTERS','3DSTATE_VIEWPORT_STATE_POINTERS_SF_CLIP',
         '3DSTATE_SCISSOR_STATE_POINTERS','COLOR_CALC_STATE','BLEND_STATE']
for n in names:
    m = re.search(r'struct GFX7_'+re.escape(n)+r' \{', s)
    if m:
        end = s.index('\n};', m.end())
        body = s[m.start():end]
        print('='*10, n)
        print(body)
