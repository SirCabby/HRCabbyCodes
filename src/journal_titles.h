#pragma once

// The journal's collections and entries under the names the game shows for them
// (English). Which entries there are, and in which collection, is read from the
// game's own table; these are the titles only. An entry that is not in here is
// shown by its tag.
namespace hrcc {

struct JournalTitle {
  const char* tag;  // the entry's gameplay tag, or the collection's row in the game's table
  const char* title;
};

constexpr JournalTitle kCollectionTitles[] = {
    {"CultSurveillanceReport", "Surveillance Reports"},
    {"Cenobites", "A History of the Cenobites"},
    {"CultMemos", "Cult Memos"},
    {"CultistConfessions", "Cultist Confessions"},
    {"BrunosRamblings", "Ramblings of an Artist"},
    {"BrunosTapes", "Bruno's Tapes"},
    {"SeanCharlotte", "Sean and Charlotte"},
    {"PsalmsSermons", "Psalms and Sermons"},
    {"ArtPlacards", "Bruno's Art Exhibits"},
    {"MarloweAutoBio", "Marlowe's Autobiography"},
    {"SOMLetters", "Love Letters"},
    {"PostIts", "Post-it Notes"},
    {"MarloweTapes", "Marlowe's Tapes"},
    {"SistersDiary", "Sister of Mercy's Tapes"},
    {"Detective", "The Clairport Detective"},
    {"BunnyGirl", "For You, Daddy-O"},
};

constexpr JournalTitle kEntryTitles[] = {
    // Surveillance Reports
    {"JournalEntries.Note.EP1_07", "Surveillance Report: AIDAN LYNCH"},
    {"JournalEntries.Note.EP1_08", "Surveillance Report: YOON SUN-HEE"},
    {"JournalEntries.Note.EP1_13", "Surveillance Report: CHARLOTTE STRAUSS"},
    {"JournalEntries.Note.EP2_04", "Surveillance Report: SEAN LASCHENSKI"},
    {"JournalEntries.Note.EP1_12", "Surveillance Report: ZORA BECKETT"},
    // A History of the Cenobites
    {"JournalEntries.Note.EP1_21", "Chapter 2, Configurations"},
    {"JournalEntries.Note.EP1_22", "Chapter 4, Orno"},
    {"JournalEntries.Note.EP1_23", "Chapter 3, Cenobites"},
    {"JournalEntries.Note.EP4_02", "Chapter 6, Eremites"},
    {"JournalEntries.Note.EP4_13", "Chapter 7, Rejects of the Labyrinth"},
    {"JournalEntries.Note.EP5_01", "Chapter 8: The Unworthy"},
    // Cult Memos
    {"JournalEntries.Note.EP1_01", "Formaldehyde Reminder"},
    {"JournalEntries.Note.EP1_02", "The Mysterious Old Woman"},
    {"JournalEntries.Note.EP4_01", "Bruno's Regeneration Requirements"},
    {"JournalEntries.Note.EP5_02", "Underground Entrance"},
    // Cultist Confessions
    {"JournalEntries.Note.EP1_05", "Hell on Earth"},
    {"JournalEntries.Note.EP3_07", "Through the Valley of Pain and Pleasure"},
    {"VideoTape.S3PhoneCallMansion", "Need More Offerings"},
    {"VideoTape.S4CultistAmazed", "Sold on the Cult"},
    {"Videotape.S4SoMGuard", "Sister of Fury"},
    {"VideoTape.S4SexDate", "Sister of Envy"},
    {"JournalEntries.Note.EP5_04", "Marlowe Grows Frustrated"},
    {"VideoTape.S5CultistTape", "A Cultist Glimpses the Truth"},
    // Ramblings of an Artist
    {"JournalEntries.Note.EP1_03", "The heart, the heart, the HEART!"},
    {"JournalEntries.Note.EP3_02", "This box, not like the others..."},
    {"JournalEntries.Note.EP3_03", "Such fine work..."},
    {"JournalEntries.Note.EP3_05", "Pain, the proof of life..."},
    {"JournalEntries.Note.EP3_06", "Denying our impulses..."},
    {"JournalEntries.Note.EP3_08", "She calls from the dark..."},
    {"JournalEntries.Note.EP3_10", "The limbs, gone..."},
    {"JournalEntries.Note.EP3_11", "I let her drown me..."},
    {"JournalEntries.Note.EP3_19", "The year I was born..."},
    {"JournalEntries.Note.EP5_05", "Oh it all makes sense now..."},
    {"JournalEntries.Note.EP5_08", "She sang to me..."},
    // Bruno's Tapes
    {"VideoTape.SurgeonTape01", "Hellbound Couple"},
    {"VideoTape.S3BrunoTableTape", "Bruno's Frustration"},
    {"VideoTape.ProphetTape2", "A Moment of Resurrection"},
    {"VideoTape.SurgeonTape02", "Bruno Talks about Zora"},
    // Sean and Charlotte
    {"JournalEntries.Note.EP1_09", "A Threat"},
    {"JournalEntries.Note.EP2_01", "The Gravekeeper's Promise"},
    {"VideoTape.S2CharlotteGoodbye", "The Fanatic's Parting Gift"},
    {"JournalEntries.Note.EP2_02", "The Fanatic's Goodbye"},
    {"JournalEntries.Note.EP3_01", "The Gravekeeper's Hunt"},
    {"VideoTape.S3CabinTape", "The Fanatic Grows Bored"},
    {"JournalEntries.Note.EP3_12", "The Gravekeeper Falters"},
    {"VideoTape.S2GravediggerSuicide", "The Gravekeeper's Goodbye"},
    {"JournalEntries.Note.EP3_13", "Suicide Note"},
    // Psalms and Sermons
    {"JournalEntries.Note.EP1_10", "\"As you enter now these halls...\""},
    {"JournalEntries.Note.EP1_18", "The World Unveiled, 04/17/2002"},
    {"JournalEntries.Note.EP1_19", "The Road to Rebirth, 01/10/2002"},
    {"JournalEntries.Note.EP3_04", "\"Upon the hill stands a wych elm\""},
    {"JournalEntries.Note.EP5_10", "The New World Awaits, 10/06/2004"},
    // Bruno's Art Exhibits
    {"JournalEntries.Note.EP1_14", "LIMITS, by Bruno Keller"},
    {"JournalEntries.Note.EP1_15", "METAMORPHOSIS, by Bruno Keller"},
    {"JournalEntries.Note.EP1_16", "CONJOINED, by Bruno Keller"},
    {"JournalEntries.Note.EP1_11", "LEVIATHAN, by Bruno Keller"},
    {"JournalEntries.Note.EP3_09", "HUNGER, by Bruno Keller"},
    {"JournalEntries.Note.EP5_06", "VOYEUR, by Bruno Keller"},
    {"JournalEntries.Note.EP5_07", "CONGREGATION, by Bruno Keller"},
    // Marlowe's Autobiography
    {"JournalEntries.Note.EP1_17", "Preface"},
    {"JournalEntries.Note.EP3_14", "Chapter 1, Early Life"},
    {"JournalEntries.Note.EP4_14", "Chapter 2, Exploring the Mind"},
    {"JournalEntries.Note.EP4_09", "Chapter 3, The Scarlet Church"},
    {"JournalEntries.Note.EP4_10", "Chpater 4, The Church Reborn"},
    {"JournalEntries.Note.EP5_09", "Chapter 10, The World to Come"},
    // Love Letters
    {"JournalEntries.Note.EP1_20", "Letter from Layla"},
    {"JournalEntries.Note.EP4_03", "Letter from Michael"},
    {"JournalEntries.Note.EP4_11", "Letter from Bret"},
    {"JournalEntries.Note.EP4_12", "Letter from Sarah"},
    // Post-it Notes
    {"JournalEntries.Note.EP1_04", "In Case of a Power Outage"},
    {"JournalEntries.Note.EP2_03", "Test out the box..."},
    {"JournalEntries.Note.EP2_05", "Missed you..."},
    {"JournalEntries.Note.EP2_06", "Tying me up like that..."},
    {"JournalEntries.Note.EP3_15", "Stay sober..."},
    {"JournalEntries.Note.EP3_16", "Staying at Jess'..."},
    {"JournalEntries.Note.EP3_17", "Won't be coming home..."},
    {"JournalEntries.Note.EP3_18", "Wanted to say sorry..."},
    {"JournalEntries.Note.EP4_05", "I went out for a walk..."},
    {"JournalEntries.Note.EP4_06", "You dinner is in the fridge..."},
    {"JournalEntries.Note.EP4_07", "Make up..."},
    {"JournalEntries.Note.EP4_08", "I shouldn't have exploded like that..."},
    // Marlowe's Tapes
    {"VideoTape.S3LeaderTape", "Marlowe's Vision of the Future"},
    {"VideoTape.S4CultIdeology", "Marlowe on Human Experience"},
    {"VideoTape.S4Leviathan", "Marlowe on Leviathan the Revealer"},
    // Sister of Mercy's Tapes
    {"VideoTape.S1SoMTape01", "To Fear and Love Marlowe"},
    {"VideoTape.S4SoMBefore", "Before the Sister's Transformation"},
    {"VideoTape.S4SoMAfter", "After the Sister's Transformation"},
    // The Clairport Detective
    {"VideoTape.S1DetectiveTape", "Got Himself Gutted"},
    // For You, Daddy-O
    {"VideoTape.S4Bunny", "The Girl in White Escapes"},
};

}  // namespace hrcc
