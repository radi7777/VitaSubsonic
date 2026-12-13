/* Suche in den Listen vom Server, die ohnehin auf der Karte liegen: sofort da, auch ohne Netz. */
#ifndef SEARCH_H
#define SEARCH_H
#include "ui.h"
/* Alle Woerter muessen in Titel, Interpret oder Album stehen; Gross/Klein und Akzente sind egal.
 * *out: erst die *albums Alben (saved = 1, id = Album), dann die Titel. Rueckgabe: Zahl der Zeilen. */
int search_lists(const char *query, const Album *a, int na, const Track *t, int nt, Track **out, int *albums);
#endif
