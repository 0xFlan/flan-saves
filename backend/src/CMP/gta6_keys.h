/* Generated from SaveGarage 1.63.1 joaat names and tables; ammo caps and consumable limits as of 1.70.0. GPL-3.0; see NOTICE. */
#ifndef GARLIC_GTA6_KEYS_H
#define GARLIC_GTA6_KEYS_H
#include <stdint.h>
#define G6_CODE_KEY "$0x7a47cb05"
#define G6_SCRIPT_KEY "$0x24d043f2"
#define G6_SAVED_CHALLENGE_SETS_KEY "$0x0d01aa6b"
#define G6_STAT_BASE_TABLE "$0x50983a95"
#define G6_STAT_QUAL_TABLE "$0x592f1d24"
#define G6_STAT_OWNER_TABLE "$0xe93457ea"
#define G6_STAT_BASE "$0x92f37a48"
#define G6_STAT_QUAL "$0x4d20ff5b"
#define G6_STAT_OWNER "$0x46be9d78"
#define G6_STAT_VALUE "$0x450ce2f0"
#define G6_INV_ROOT "$0x789bdd41"
#define G6_INV_MAIN "$0xfc8f2620"
#define G6_INV_GUID "$0xb4bfeab1"
#define G6_INV_PARENT "$0xc5730137"
#define G6_INV_ITEM "$0xbe8e255c"
#define G6_INV_SLOT "$0x12ae4287"
#define G6_INV_QTY "$0xe3fead7a"
#define G6_INV_FLAG "$0x63b44f39"
#define G6_INV_ITEMS "$0xabb1e011"
#define G6_INV_PARENTS "$0xd558e4da"
#define G6_LEDGER_ROOT "$0x45a134ec"
#define G6_LEDGER_CHECKING "$0x1e1e8a08"
#define G6_LEDGER_SAVINGS "$0xf4a14422"
#define G6_LEDGER_PENDING "$0x92a8e532"
#define G6_LEDGER_ENTRY "$0x9d8e7980"
#define G6_LEDGER_OWNER "$0x6d0bd92f"
#define G6_LEDGER_DELTA "$0xa662d8be"
#define G6_LEDGER_BALANCE "$0x818f6f6d"
#define G6K_SAVED_CHALLENGE_SETS 0x0d01aa6bu
#define G6K_CHALLENGE_SET_ID 0xe3232852u
#define G6K_SAVED_CHALLENGES 0x272d68adu
#define G6K_P_SAVE_PARAM 0xb7440b46u
#define G6K_CHALLENGE_ID 0xb96168eeu
#define G6K_IS_COMPLETE 0x5b6d61b8u
#define G6K_UNLOCK_ITEM_HASH_ARRAY 0xc17a88ebu
#define G6K_UNLOCK_ITEM_PACKED_DATA_ARRAY 0xd681b464u
#define G6K_CHALLENGESCOMPLETED 0xa1a4b648u
#define G6K_STORY000 0x5b5eeffeu
#define G6K_CHARLUCIA 0xb3634b85u
#define G6K_CHARJASON 0x25350e5cu
#define G6K_MONEYOWNEDNOWBANK 0xf910bc27u
#define G6K_MONEYOWNEDNOW 0xfac57990u
#define G6K_MONEYOWNEDNOWSAVINGS 0x76ec53b8u
#define G6K_MONEYOWNEDNOWPOCKET 0x6cd9e9f2u
#define G6K_MONEYOWNEDNOWSTASH 0xb2b08393u
#define G6K_LIFETIMEMONEYEARNED 0xd5188146u
#define G6K_TOTALPROGRESSMADE 0xd3526971u
#define G6K_CURRENCY_CASH 0x7c407083u
#define G6K_BANK_CHECKING 0x33d93b8cu
#define G6K_BANK_SAVINGS 0x3cc125deu
#define G6K_PROPERTY_STORAGE 0xbad2e902u
#define G6K_SLOTID_BANKS 0xc83ae766u
#define G6K_SLOTID_CASH_CONTAINER 0x58dd14dau
#define G6K_SLOTID_CASH_20000 0xf8248dc6u
#define G6K_SLOTID_POCKET 0xdfb35a06u
#define G6K_SLOTID_AMMO 0xb0117842u
#define G6K_SLOTID_CURRENCY 0xce548cf5u
#define G6K_SLOTID_CASH_400000 0xa4373f43u
#define G6K_SLOTID_CASH_500000 0x8d339a67u
#define G6K_SLOTID_CASH_1000000 0x3afc3978u
#define G6K_SLOTID_CASH_5000 0x937a1270u
#define G6K_SLOTID_CASH_95000 0x788d0627u
typedef struct { uint32_t hash; const char *type; int full; } g6_ammo_type_t;
static const g6_ammo_type_t G6_AMMO_TYPES[] = {
    {0x743d4f54u, "pistol", 100},
    {0x64356159u, "revolver", 100},
    {0x6c7d23b8u, "smg", 300},
    {0x0d05319fu, "rifle", 300},
    {0x90083d3bu, "shotgun", 100},
    {0x4c98087bu, "sniper", 80},
    {0x7bcb8955u, "marksman", 120},
    {0x6aa1343fu, "mg", 200},
    {0x9fc5c882u, "minigun", 300},
    {0x0fbfda6fu, "sporting", 200},
    {0x2144350eu, "thrown_grenade", 5},
    {0xf84b15c2u, "thrown_bomb", 5},
    {0x96a68870u, "launched_rpg", 5},
    {0x57bd498fu, "launched_grenade", 12},
    {0x171f0cf9u, "special_flare", 6},
    {0x7ee6caa1u, "special_stun", 12},
    {0x5633f9d5u, "molotov", 5},
    {0x9aaa64acu, "thrown_flashbang", 5},
    {0xc2a7045au, "pistol_rubber", 100},
    {0x30240037u, "rifle_rubber", 300},
    {0x8328416bu, "sniper_non_lethal", 80},
    {0x785b097bu, "speargun", 10},
};
#define G6_AMMO_TYPE_COUNT 22
typedef struct { uint32_t hash; const char *key; int most; } g6_consumable_t;
static const g6_consumable_t G6_CONSUMABLES[] = {
    {0x11b52f05u, "adrenaline", 3},
    {0x2d06662eu, "zombix", 5},
    {0x3c9c3511u, "cigarettes", 40},
    {0x2c9435b6u, "cigar", 3},
    {0xdbeca8c0u, "vape", 3},
    {0xa1de5a95u, "joint", 3},
    {0x06210773u, "manifestick", 10},
    {0x38586be1u, "manifestick_pure", 10},
    {0x86c4f67du, "coke", 5},
};
#define G6_CONSUMABLE_COUNT 9
#endif
