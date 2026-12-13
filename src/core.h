/* Verbindet Oberflaeche, Server und Abspieler. Alles hier laeuft im Hauptfaden;
 * Netzarbeit geht als Auftrag an einen Arbeitsfaden und kommt in core_tick() zurueck. */
#ifndef CORE_H
#define CORE_H
int  core_init(const char *data_dir);
void core_tick(void);                           /* jedes Bild, vor ui_draw */
void core_save(void);                           /* Warteschlange und Stelle sichern */
int  core_typing(void);                         /* Bildschirmtastatur ist offen */
#endif
