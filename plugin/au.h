// What au.c and its window, au_view.m, know of each other.
#ifndef DRIP_AU_H
#define DRIP_AU_H

typedef struct Au Au;

enum { AU_ITSELF = 64000 }; // a property of our own: the `Au` behind an AudioUnit
#define AU_VIEW_FACTORY "DripSynthAUViewFactory_1"

// `holder` is the view that drip's own goes into. A window that opens later takes over from the one before.
int au_view_open(Au *au, void *holder, int *width, int *height);
void au_view_close(Au *au, void *holder);
void au_view_resize(Au *au, void *holder, int width, int height);

// au_view.m has these.
void au_holder_resize(void *holder, int width, int height); // drip wants another size
void au_holder_forget(void *holder);                        // its plugin is gone, or its window is elsewhere

#endif
