// Not in the original. Strengths a new person (YR_PERSON) gets where the shaders of Nobody mix four numbers fitted to portraits of
// their own man at 8, 24, 58 and 90 years. None of his columns is used here: 0 leaves a hand-drawn correction out, 1 leaves the
// formula as it is, everything else says where it comes from. What was measured on the person sits in the identity file (SkinParams).
#ifndef YR_PERSON_LOOK
#define YR_PERSON_LOOK

// Drawn after portraits, left out.
static const float LOOK_KIB = 0.0, LOOK_KIK = 0.0, LOOK_KIO = 0.0, LOOK_KIP = 0.0, LOOK_KIS = 0.0, LOOK_KIH = 0.0; // temple
static const float LOOK_BAF = 0.0, LOOK_BAG = 0.0, LOOK_BAL = 0.0, LOOK_BAT = 0.0, LOOK_BAX = 1.0, LOOK_BAY = 0.0; // light painted under the nose
static const float LOOK_SAKR = 0.0, LOOK_SAKT = 1.0, LOOK_SAKU = 1.0;                                              // soft limit of the gloss on the temple
static const float LOOK_SKA = 1.0, LOOK_KSL = 0.0, LOOK_SRU = 0.0, LOOK_SRL = 0.0, LOOK_SRG = 1.0;                 // ridge and fibres beside the brow
static const float LOOK_SRT = 0.0, LOOK_SRS = 0.0, LOOK_SRP = 0.0, LOOK_SRQ = 0.0, LOOK_SRN = 0.0;
static const float LOOK_KPMEL = 0.0, LOOK_KPKAN = 0.0, LOOK_KPKAP = 1.0, LOOK_KPGL = 0.0;                          // colour of the lids
static const float LOOK_KULG = 0.0, LOOK_KULT = 0.0, LOOK_YAS_KULAK = 0.0;                                         // light added to the ears
static const float LOOK_KPNEMY = 1.0, LOOK_GOZYK = 0.0;

// Nostrils: dark from the rim inwards, half as wide as a mean nostril (5 mm) is.
static const float LOOK_DELIKO = 0.0, LOOK_DELIKB = 2.5;

// Closed lids. The lashes lie over the cheek: about 8 mm long, at 30 degrees to the view of a face seen from the front. Some 90 hairs of
// 0.07 mm over 28 mm, crossing in two or three layers, hide 0.25 to 0.5 of what lies behind; light passes them twice: ln(1 - 0.5).
static const float LOOK_KKSB = 4.0, LOOK_KKSG = 0.69, LOOK_KKPU = 0.0, LOOK_KKPA = 1.0;
static const float LOOK_KPIZ = 0.2; // the opened-out fold; its place and darkness while open are measured (lid_fold, lid_line)
// ln amplitudes of light, of its slow and fine part, of blood, melanin, fine vessels, and height in mm of the skin of the lid: about a
// tenth of the colour, the mottling skin shows everywhere, and the relief of a 20 to 30 um deep net.
static const Array<float, 7> LOOK_KPD = { 0.03, 0.03, 0.0, 0.10, 0.10, 0.05, 0.012 };
static const float LOOK_CVSUS = 0.35; // share of the pores and furrows the thin skin around the eyes does not have

// Relief between the pores and on the nose, for skin that is neither a child's nor aged: the drawn furrows, broken vessels and
// blotches of an old nose are gone, openings are 0.12 to 0.25 mm wide.
static const float LOOK_KBYG = 1.0, LOOK_KBYR = 0.5, LOOK_KBYL = 0.5, LOOK_KBAL = 0.0, LOOK_KBYD = 1.0, LOOK_KBYT = 1.0, LOOK_KBYC = 0.5;
static const float LOOK_KBZB = 0.5, LOOK_KBZQ = 0.0, LOOK_KBZY = 0.5, LOOK_KBZI = 0.5, LOOK_KBZW = 0.0, LOOK_KBZL = 0.0, LOOK_KBZN = 0.5;

// Ears: the skin's own reflectance at normal incidence (the factors 0.6 and 0.8 stand in the formula), fine colour like the rest.
static const float LOOK_KPAR0 = 1.0 / 0.6, LOOK_KPAR = 1.0 / 0.8, LOOK_KULB = 0.1, LOOK_KULKEN = 0.05;

#endif
