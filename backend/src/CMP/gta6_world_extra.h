/* The World edit's character parts (player.py, levels.py, growth.py; gta6_attrs.c), held apart from g6_edits_t so
 * gta6_internal.h needn't include gta6_attrs.h. */
#ifndef GARLIC_GTA6_WORLD_EXTRA_H
#define GARLIC_GTA6_WORLD_EXTRA_H

#include "gta6_attrs.h"

#include "gta6_worldx.h"

struct g6_world_extra {
    int has_player;
    g6_player_choice_t player;
    int has_levels;
    g6_levels_choice_t levels;
    int has_growth;
    g6_growth_choice_t growth;
    int has_radio, has_news, has_contacts, has_teleport;
    g6_teleport_t teleport;
    g6_contacts_t contacts;
    g6_radio_t radio;
    g6_news_t news;
};

#endif
