# Proposed fix for Minimap Rotator 1.0.2: per-frame VirtualQuery (about 21 % of TW's main thread)

Not applied: `Minimap_Rotator` is a separate project. Evidence: `docs/profiles/ANALYSIS_2026-11-13_1v1.md`, finding 1.

## Cause
`mr_camera_angle` (`source/camera_adapter.c`) runs on every radar view-box draw and calls `readable()` four times. `readable()` calls `VirtualQuery`, whose cost grows with the size of the memory region holding the pointer (measured: 2.1 ms per call on a 768 MB region). The game's display and camera-manager objects live in large committed regions, so the four checks cost 6.6 to 8.4 ms per frame.

## Fix
`VirtualQuery` only proves the page is mapped; it does not protect against a freed-but-still-mapped object either way. Re-checking an unchanged pointer every frame adds nothing, so validate a pointer only when its value changes:

```c
/* camera_adapter.c */
typedef struct {const void *p;SIZE_T bytes;int ok;} Checked;
static int readable_cached(Checked *c,const void *p,SIZE_T bytes){
 if(c->p!=p||c->bytes<bytes){c->p=p;c->bytes=bytes;c->ok=readable(p,bytes);}
 return c->ok;
}
int mr_camera_angle(double *angle){
 static Checked c_display,c_manager,c_array,c_camera;
 ...
 if(!readable_cached(&c_display,display,4)||!readable_cached(&c_manager,manager,0x28))return 0;
 ...
 if(hi<lo||hi-lo>4096||index>=(hi-lo)/4||!readable_cached(&c_array,start,(index+1)*4)||!readable_cached(&c_camera,start[index],4))return 0;
```

(`mr_camera_bind` can keep its one-time `readable()` calls.) Reset the four caches in `mr_camera_bind` if the DLL can rebind.

Expected effect: those calls drop from four per frame to a handful per match; the 1v1 captures would return to the 30 fps / 15 Hz cap (inferred, to be measured).

## Also worth doing in the same DLL
`compose()` (`source/composite.c`) creates a render-target texture and a `D3DSBT_ALL` state block on every Present. Keep the texture (recreate on size change or device reset) and the state block (release on reset) across frames. Lower gain, not measured separately.
