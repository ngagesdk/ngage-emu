/* Between the user interface and link.c, as files in the system's memory. */
#ifndef LINK_H
#define LINK_H

#define LINK_STATUS  "/link" /* none, ready, pairing, "pin 123456", paired or connected */
#define LINK_ADDRESS "/link.address"
#define LINK_PAIR    "/link.pair" /* made to allow pairing for two minutes */
#define LINK_PIN     6

/* PhantomLink's bridge, see bridge.h. A device is a line: address, blank, name. */
#define LINK_FIND   "/link.find"                    /* made to look for devices */
#define LINK_FOUND  "/link.found"                   /* those in reach */
#define LINK_CHOICE "/link.choice"                  /* the one that is chosen, to ask it for its channel */
#define LINK_STATE  "/link.state"                   /* search, found, ask, ok, lost, none (it is no bridge) or card (not saved) */
#define LINK_GAME   "/link.game"                    /* there while a game connects to the bridge */
#define BRIDGE_FILE "/card/nglinux/link/bridge.txt" /* address, channel, name */

#endif
