#include "fps_counter.h"
#include "frontend/runtime_mode.h"
#include <aurora/aurora.h>
#include <aurora/imgui.h>
#include <unordered_map>
#include <string>
#include <cstdlib>
extern "C" uint8_t* aurora_load_png_rgba(const char* path, uint32_t* width, uint32_t* height);
#include "netplay/game_layout.h"
#include "controls_model.h"
#include "options_notebook.h"
#include "options_touch.h"
#include "spm_port.h"
#include "touch_settings.h"
#include "netplay_lobby.h"
#include "netplay_ui.h"
#include "settings_overlay.h"

#include "audio_backend.h"
#include "aurora_events.h"
#include "controller_button_names.h"
#include "controller_mapping_wizard.h"
#include "input_bindings.h"
#include "keybinds.h"
#include "game_graphics_options.h"
#include "music_attenuation.h"
#include "runtime_config.h"
#include "display_settings.h"
#include <dolphin/gx/GXAurora.h>
#include "runtime_log.h"
#include "memory.h"
#include "wii_remote_input.h"
#include "virtual_remote.h"
#if defined(__SWITCH__)
#include "sdl3_shim.h"  // the one declaration of the pad form query
#include "pad_binding_migration.h"
#endif

#include <imgui.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_timer.h>

#include <array>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <cfloat>
#include <functional>
#include <mutex>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <shellapi.h>
#endif

#include <dolphin/pad.h>

extern "C" void PAD_HLE_SetRumbleEnabled(bool enabled);
#include <dolphin/vi.h>
#include <aurora/aurora.h>
#include <aurora/gfx.h>
#include "spm_map_sweep.h"
#include "spm_radial.h"
#include "spm_prepare_graphics.h"
#include "updater.h"
#include "mod_install.h"
#include "mod_runtime.h"
#include <SDL3/SDL_misc.h>
#include <filesystem>
#include <vector>
#include <fstream>
#include <cstring>

extern "C" int g_gxFrameCount;
// projects/spm/pal/tools/make_pal_runtime.py sets this to 1 in the PAL engine (the Options menu's Language row).
#define SPM_REGION_PAL 0
void VI_HLE_SetSpeed(uint32_t speed);

// Defined in runtime/src/hle/audio/ax_mix.cpp. That header is private to the HLE
// directory and is not on this target's include path.

namespace AxDspHle {
void SetMixWorkerEnabled(bool enabled);
}

#if SPM_PORT_UI
// The deko interposer's diag surface (switch/deko/dk.h, defined in device.cpp
// in the spm_deko library, which the product links). Declared here rather
// than included: dk.h pulls in deko3d and the shader translator, which the
// runtime target does not build against. Signatures match dk.h. (These
// declarations lived in the Developer shell's file until its rows moved into
// the Options menu's Diagnostics page.)
namespace swdk {
bool diag_set(const char* key, bool on);
bool diag_get(const char* key);
void diag_reset_defaults();
void diag_flush_all(const char* reason);
uint64_t diag_present_count();
void log_flush();
#if SPM_TOUCH_UI
void diag_init();           // the phone's own set of the same switches (spm_port_diag.cpp)
std::string diag_path();
#endif
}  // namespace swdk
#endif

namespace settings_overlay {
namespace {

// How Prepare graphics is stopped, wherever it says so.
#if SPM_TOUCH_UI
constexpr const char* kPrepareStopHint = "Hold a finger on the screen to stop";
#else
constexpr const char* kPrepareStopHint = "Hold B to stop";
#endif
#if SPM_PORT_UI && !SPM_TOUCH_UI  // (the phone's cover has no card to put it on)
constexpr const char* kPortCredit = "Switch port by Elad";
#endif
struct DebugText { const char* text[5]; };   // en, de, fr, es, it
constexpr DebugText kDebugText[] = {
    {{"Map", "Karte", "Carte", "Mapa", "Mappa"}},
    {{"Door (optional)", "Tür (optional)", "Porte (facultatif)", "Puerta (opcional)", "Porta (facoltativo)"}},
    {{"Warp to this map", "Zu dieser Karte teleportieren", "Aller à cette carte", "Ir a este mapa", "Vai a questa mappa"}},
    {{"Warp: story progress and flags are not changed.", "Teleport: Story-Fortschritt und Flags bleiben unverändert.", "Téléportation : la progression et les flags ne changent pas.", "Teletransporte: el progreso y los flags no cambian.", "Teletrasporto: progresso e flag non cambiano."}},
    {{"Filter", "Filter", "Filtre", "Filtro", "Filtro"}},
    {{"Item id", "Item-ID", "ID de l'objet", "ID del objeto", "ID oggetto"}},
    {{"Add to inventory", "Zum Inventar hinzufügen", "Ajouter à l'inventaire", "Añadir al inventario", "Aggiungi all'inventario"}},
    {{"Remove", "Entfernen", "Retirer", "Quitar", "Rimuovi"}},
    {{"Add returns %d (1 = added, 0 = no room)", "Ergebnis: %d (1 = hinzugefügt, 0 = kein Platz)", "Résultat : %d (1 = ajouté, 0 = plus de place)", "Resultado: %d (1 = añadido, 0 = sin espacio)", "Risultato: %d (1 = aggiunto, 0 = nessuno spazio)"}},
    {{"Adds the character / Pixl and makes it selectable.", "Fügt die Figur / den Pixl hinzu und macht sie wählbar.", "Ajoute le personnage / Pixl et le rend sélectionnable.", "Añade el personaje / Pixl y lo hace seleccionable.", "Aggiunge il personaggio / Pixl e lo rende selezionabile."}},
    {{"Coins", "Münzen", "Pièces", "Monedas", "Monete"}},
    {{"Add coins", "Münzen hinzufügen", "Ajouter des pièces", "Añadir monedas", "Aggiungi monete"}},
    {{"HP", "HP", "PV", "PS", "PS"}},
    {{"Max HP", "Max. HP", "PV max", "PS máx.", "PS max"}},
    {{"Set HP", "HP setzen", "Fixer les PV", "Fijar PS", "Imposta PS"}},
    {{"Story position (GSW 0): %d", "Story-Position (GSW 0): %d", "Position de l'histoire (GSW 0) : %d", "Posición de la historia (GSW 0): %d", "Posizione della storia (GSW 0): %d"}},
    {{"Set", "Setzen", "Fixer", "Fijar", "Imposta"}},
    {{"GSW index", "GSW-Nummer", "Numéro GSW", "Número GSW", "Numero GSW"}},
    {{"Value (0-255)", "Wert (0-255)", "Valeur (0-255)", "Valor (0-255)", "Valore (0-255)"}},
    {{"Set GSW", "GSW setzen", "Fixer GSW", "Fijar GSW", "Imposta GSW"}},
    {{"Flag (GSWF)", "Flag (GSWF)", "Flag (GSWF)", "Flag (GSWF)", "Flag (GSWF)"}},
    {{"Clear", "Löschen", "Effacer", "Borrar", "Cancella"}},
    {{"Read", "Lesen", "Lire", "Leer", "Leggi"}},
    {{"Last read: %d", "Zuletzt gelesen: %d", "Dernière lecture : %d", "Última lectura: %d", "Ultima lettura: %d"}},
    {{"Map name", "Kartenname", "Nom de la carte", "Nombre del mapa", "Nome della mappa"}},
    {{"Position (X Y Z)", "Position (X Y Z)", "Position (X Y Z)", "Posición (X Y Z)", "Posizione (X Y Z)"}},
    {{"Controller inputs", "Controller-Eingaben", "Touches pressées", "Botones pulsados", "Tasti premuti"}},
    {{"Map %s", "Karte %s", "Carte %s", "Mapa %s", "Mappa %s"}},
    {{"Read current values", "Aktuelle Werte lesen", "Lire les valeurs actuelles", "Leer valores actuales", "Leggi valori attuali"}},
    {{"Level", "Level", "Niveau", "Nivel", "Livello"}},
    {{"Attack", "Angriff", "Attaque", "Ataque", "Attacco"}},
    {{"Arcade tokens", "Spielhallen-Marken", "Jetons d'arcade", "Fichas de arcade", "Gettoni arcade"}},
    {{"now %d", "aktuell %d", "actuel %d", "actual %d", "attuale %d"}},
    {{"Not in a map.", "Nicht in einer Karte.", "Pas dans une carte.", "No estás en un mapa.", "Non in una mappa."}},
    {{"Click an entry to remove it. Add items from the Items menu.", "Eintrag anklicken zum Entfernen. Items über das Menü Items hinzufügen.", "Cliquez sur une entrée pour la retirer. Ajoutez des objets depuis le menu Objets.", "Haz clic en una entrada para quitarla. Añade objetos desde el menú Objetos.", "Fai clic su una voce per rimuoverla. Aggiungi oggetti dal menu Oggetti."}},
    {{"Key items", "Schlüssel-Items", "Objets clés", "Objetos clave", "Oggetti chiave"}},
    {{"Usable items", "Benutzbare Items", "Objets utilisables", "Objetos usables", "Oggetti usabili"}},
    {{"Characters and Pixls", "Figuren und Pixls", "Personnages et Pixls", "Personajes y Pixls", "Personaggi e Pixl"}},
    {{"  [selectable]", "  [wählbar]", "  [sélectionnable]", "  [seleccionable]", "  [selezionabile]"}},
    {{"Title screen", "Titelbildschirm", "Écran titre", "Pantalla de título", "Schermata del titolo"}},
    {{"  [in use]", "  [aktiv]", "  [utilisé]", "  [en uso]", "  [in uso]"}},
    {{"The character you play can't be removed.", "Die gespielte Figur kann nicht entfernt werden.", "Le personnage joué ne peut pas être retiré.", "No se puede quitar al personaje que juegas.", "Il personaggio che usi non può essere rimosso."}},
    {{"Remove all Pixls", "Alle Pixls entfernen", "Retirer tous les Pixls", "Quitar todos los Pixls", "Rimuovi tutti i Pixl"}},
    {{"Type", "Typ", "Type", "Tipo", "Tipo"}},
    {{"Number", "Nummer", "Numéro", "Número", "Numero"}},
    {{"Value", "Wert", "Valeur", "Valor", "Valore"}},
    {{"Pit", "Pit", "Puits", "Foso", "Pozzo"}},
    {{"Floor", "Etage", "Étage", "Piso", "Piano"}},
    {{"Room %s (experimental)", "Raum %s (experimentell)", "Salle %s (expérimental)", "Sala %s (experimental)", "Stanza %s (sperimentale)"}},
    {{"Warp", "Teleport", "Téléporter", "Teletransportar", "Teletrasporta"}},
    {{"Warp / TP", "Teleport", "Téléportation", "Teletransporte", "Teletrasporto"}},
    {{"Story / Variables", "Story / Variablen", "Histoire / Variables", "Historia / Variables", "Storia / Variabili"}},
    {{"Items", "Items", "Objets", "Objetos", "Oggetti"}},
    {{"Inventory", "Inventar", "Inventaire", "Inventario", "Inventario"}},
    {{"Pit of 100 Trials", "Grube der 100 Prüfungen", "Puits des 100 épreuves", "Foso de las 100 pruebas", "Pozzo delle 100 prove"}},
    {{"Script variables", "Skript-Variablen", "Variables de script", "Variables de script", "Variabili di script"}},
    {{"HUD displays", "HUD-Anzeigen", "Affichages HUD", "Indicadores HUD", "Indicatori HUD"}},
    {{"Stats", "Werte", "Stats", "Estadísticas", "Statistiche"}},
    {{"Characters / Pixls", "Figuren / Pixls", "Personnages / Pixls", "Personajes / Pixls", "Personaggi / Pixl"}},
    {{"Player", "Spieler", "Joueur", "Jugador", "Giocatore"}},
    {{"Flags", "Flags", "Flags", "Flags", "Flag"}},
    {{"Settings", "Einstellungen", "Réglages", "Ajustes", "Impostazioni"}},
    {{"Enhancements", "Verbesserungen", "Améliorations", "Mejoras", "Miglioramenti"}},
    {{"Network", "Netzwerk", "Réseau", "Red", "Rete"}},
    {{"Dev Tools", "Entwickler", "Outils dev", "Herramientas", "Strumenti dev"}},
    {{"Search...", "Suchen...", "Rechercher...", "Buscar...", "Cerca..."}},
    {{"General", "Allgemein", "Général", "General", "Generali"}},
    {{"Audio", "Audio", "Audio", "Audio", "Audio"}},
    {{"Graphics", "Grafik", "Graphismes", "Gráficos", "Grafica"}},
    {{"Controls", "Steuerung", "Contrôles", "Controles", "Controlli"}},
    {{"Gameplay", "Gameplay", "Jeu", "Juego", "Gioco"}},
    {{"LAN Play", "LAN-Spiel", "Jeu en LAN", "Juego en LAN", "Gioco in LAN"}},
    {{"Warp", "Teleport", "Téléporter", "Teletransportar", "Teletrasporta"}},
    {{"Flag watch", "Flag-Überwachung", "Suivi des flags", "Vigilancia de flags", "Monitor flag"}},
    {{"Display / Language", "Anzeige / Sprache", "Affichage / Langue", "Pantalla / Idioma", "Schermo / Lingua"}},
    {{"Resolution", "Auflösung", "Résolution", "Resolución", "Risoluzione"}},
    {{"Aspect", "Seitenverhältnis", "Format d'image", "Relación de aspecto", "Proporzioni"}},
    {{"Spinning coins and animated tiles", "Drehende Münzen und animierte Kacheln", "Pièces tournantes et tuiles animées", "Monedas giratorias y bloques animados", "Monete rotanti e tessere animate"}},
    {{"Watch flags", "Flags überwachen", "Surveiller les flags", "Vigilar flags", "Monitora flag"}},
    {{"Clear log", "Log leeren", "Vider le journal", "Vaciar registro", "Svuota log"}},
    {{"Changes appear here: pick up an item or open a chest to see which flag it sets.", "Änderungen erscheinen hier: Item aufheben oder Truhe öffnen, um das gesetzte Flag zu sehen.", "Les changements apparaissent ici : ramassez un objet ou ouvrez un coffre pour voir quel flag il active.", "Los cambios aparecen aquí: recoge un objeto o abre un cofre para ver qué flag activa.", "I cambiamenti appaiono qui: raccogli un oggetto o apri un forziere per vedere quale flag imposta."}},
    {{"Heal", "Heilen", "Soigner", "Curar", "Cura"}},
    {{"Set 99 coins", "99 Münzen setzen", "Mettre 99 pièces", "Poner 99 monedas", "Imposta 99 monete"}},
    {{"Unlock all characters and Pixls", "Alle Figuren und Pixls freischalten", "Débloquer tous les personnages et Pixls", "Desbloquear todos los personajes y Pixls", "Sblocca tutti i personaggi e Pixl"}},
    {{"Save position", "Position speichern", "Sauver la position", "Guardar posición", "Salva posizione"}},
    {{"Load position", "Position laden", "Charger la position", "Cargar posición", "Carica posizione"}},
    {{"Arrive at X Y Z", "Ankunft bei X Y Z", "Arriver en X Y Z", "Llegar a X Y Z", "Arriva a X Y Z"}},
    {{"Teleport", "Teleportieren", "Téléporter", "Teletransportar", "Teletrasporta"}},
    {{"Gravity:", "Schwerkraft:", "Gravité :", "Gravedad:", "Gravità:"}},
    {{"Down", "Unten", "Bas", "Abajo", "Giù"}},
    {{"Up (upside down)", "Oben (kopfüber)", "Haut (à l'envers)", "Arriba (al revés)", "Su (capovolto)"}},
    {{"Left", "Links", "Gauche", "Izquierda", "Sinistra"}},
    {{"Right", "Rechts", "Droite", "Derecha", "Destra"}},
    {{"Position: %.0f  %.0f  %.0f", "Position: %.0f  %.0f  %.0f", "Position : %.0f  %.0f  %.0f", "Posición: %.0f  %.0f  %.0f", "Posizione: %.0f  %.0f  %.0f"}},
    {{"Exit", "Beenden", "Quitter", "Salir", "Esci"}},
    {{"Close (F10)", "Schließen (F10)", "Fermer (F10)", "Cerrar (F10)", "Chiudi (F10)"}},
    {{"Menu size", "Menügröße", "Taille du menu", "Tamaño del menú", "Dimensione menu"}},
    {{"Accelerometer", "Beschleunigungssensor", "Accéléromètre", "Acelerómetro", "Accelerometro"}},
    {{"No accelerometer data yet.", "Noch keine Beschleunigungsdaten.", "Pas encore de données d'accéléromètre.", "Aún no hay datos del acelerómetro.", "Ancora nessun dato dell'accelerometro."}},
    {{"Hold still...", "Ruhig halten...", "Ne bougez pas...", "No te muevas...", "Stai fermo..."}},
    {{"Wii Remotes (Bluetooth)", "Wii-Fernbedienungen (Bluetooth)", "Wiimotes (Bluetooth)", "Wii Remotes (Bluetooth)", "Wii Remote (Bluetooth)"}},
    {{"Use WASD + mouse preset", "WASD + Maus Voreinstellung nutzen", "Utiliser le préréglage ZQSD/WASD + souris", "Usar preajuste WASD + ratón", "Usa preset WASD + mouse"}},
    {{"Applies to every port.", "Gilt für alle Ports.", "S'applique à tous les ports.", "Se aplica a todos los puertos.", "Vale per tutte le porte."}},
    {{"Presets", "Voreinstellungen", "Préréglages", "Preajustes", "Preset"}},
    {{"GameCube", "GameCube", "GameCube", "GameCube", "GameCube"}},
    {{"Master", "Gesamt", "Général", "General", "Generale"}},
    {{"Music", "Musik", "Musique", "Música", "Musica"}},
    {{"UI", "Oberfläche", "Interface", "Interfaz", "Interfaccia"}},
    {{"Voices", "Stimmen", "Voix", "Voces", "Voci"}},
    {{"Mute", "Stumm", "Muet", "Silenciar", "Muto"}},
    {{"Mute shortcut", "Stumm-Kürzel", "Raccourci muet", "Atajo de silencio", "Scorciatoia muto"}},
    {{"Devices asked for rooms directly:", "Direkt nach Räumen gefragte Geräte:", "Appareils interrogés directement pour les salons :", "Dispositivos consultados directamente:", "Dispositivi interrogati direttamente:"}},
    {{"Remove", "Entfernen", "Retirer", "Quitar", "Rimuovi"}},
    {{"Add", "Hinzufügen", "Ajouter", "Añadir", "Aggiungi"}},
    {{"Disable bloom", "Bloom deaktivieren", "Désactiver le bloom", "Desactivar bloom", "Disattiva bloom"}},
    {{"Disable copy filter", "Kopierfilter deaktivieren", "Désactiver le filtre de copie", "Desactivar filtro de copia", "Disattiva filtro di copia"}},
    {{"Skip draws while shaders compile", "Zeichnen überspringen, solange Shader kompilieren", "Ignorer les dessins pendant la compilation des shaders", "Omitir dibujos mientras se compilan shaders", "Salta i disegni durante la compilazione degli shader"}},
    {{"Show FPS", "FPS anzeigen", "Afficher les FPS", "Mostrar FPS", "Mostra FPS"}},
    {{"Graphics API: %s", "Grafik-API: %s", "API graphique : %s", "API gráfica: %s", "API grafica: %s"}},
    {{"Display mode", "Anzeigemodus", "Mode d'affichage", "Modo de pantalla", "Modalità schermo"}},
    {{"Windowed", "Fenster", "Fenêtré", "Ventana", "Finestra"}},
    {{"Borderless fullscreen", "Rahmenloser Vollbildmodus", "Plein écran sans bordure", "Pantalla completa sin bordes", "Schermo intero senza bordi"}},
    {{"Exclusive fullscreen", "Exklusiver Vollbildmodus", "Plein écran exclusif", "Pantalla completa exclusiva", "Schermo intero esclusivo"}},
    {{"Off", "Aus", "Désactivé", "Desactivado", "Disattivato"}},
    {{"240 FPS (fast PCs)", "240 FPS (schnelle PCs)", "240 FPS (PC rapides)", "240 FPS (PC rápidos)", "240 FPS (PC veloci)"}},
    {{"Frame interpolation (experimental)", "Bildinterpolation (experimentell)", "Interpolation d'images (expérimental)", "Interpolación de fotogramas (experimental)", "Interpolazione fotogrammi (sperimentale)"}},
    {{"Frame interpolation is experimental, you might find visual artifacts", "Die Bildinterpolation ist experimentell, es können Bildfehler auftreten", "L'interpolation est expérimentale, des artefacts visuels sont possibles", "La interpolación es experimental, pueden verse artefactos visuales", "L'interpolazione è sperimentale, potrebbero comparire artefatti visivi"}},
    {{"Vsync (no screen tearing)", "VSync (kein Bildreißen)", "VSync (sans déchirement d'image)", "VSync (sin desgarros de imagen)", "VSync (senza tearing)"}},
    {{"Applied when the next scene renderer is created.", "Wird beim nächsten Erstellen des Szenen-Renderers angewendet.", "Appliqué à la prochaine création du moteur de rendu de scène.", "Se aplica al crear el siguiente renderizador de escena.", "Applicato alla prossima creazione del renderer di scena."}},
    {{"Button mapping", "Tastenbelegung", "Mappage des boutons", "Asignación de botones", "Mappatura tasti"}},
    {{"Stick and trigger mapping", "Stick- und Triggerbelegung", "Mappage des sticks et gâchettes", "Asignación de sticks y gatillos", "Mappatura stick e grilletti"}},
    {{"Vibration", "Vibration", "Vibration", "Vibración", "Vibrazione"}},
    {{"Expressions (Dolphin syntax)", "Ausdrücke (Dolphin-Syntax)", "Expressions (syntaxe Dolphin)", "Expresiones (sintaxis Dolphin)", "Espressioni (sintassi Dolphin)"}},
    {{"No controller connected", "Kein Controller verbunden", "Aucune manette connectée", "Ningún mando conectado", "Nessun controller collegato"}},
    {{"Assign connected controller", "Verbundenen Controller zuweisen", "Assigner la manette connectée", "Asignar mando conectado", "Assegna controller collegato"}},
    {{"Assign a controller to edit its buttons", "Controller zuweisen, um seine Tasten zu bearbeiten", "Assignez une manette pour modifier ses boutons", "Asigna un mando para editar sus botones", "Assegna un controller per modificarne i tasti"}},
    {{"Click a binding, then press an input. No input for 10 seconds clears it.", "Belegung anklicken, dann eine Eingabe drücken. Ohne Eingabe nach 10 Sekunden wird sie gelöscht.", "Cliquez sur une touche puis appuyez sur une entrée. Sans entrée pendant 10 secondes, elle est effacée.", "Haz clic en un botón y pulsa una entrada. Sin entrada en 10 segundos se borra.", "Fai clic su un tasto e premi un input. Senza input per 10 secondi viene cancellato."}},
    {{"LT / L2 = left trigger. RT / R2 = right trigger.", "LT / L2 = linker Trigger. RT / R2 = rechter Trigger.", "LT / L2 = gâchette gauche. RT / R2 = gâchette droite.", "LT / L2 = gatillo izquierdo. RT / R2 = gatillo derecho.", "LT / L2 = grilletto sinistro. RT / R2 = grilletto destro."}},
    {{"LB / L1 = left shoulder. RB / R1 = right shoulder.", "LB / L1 = linke Schultertaste. RB / R1 = rechte Schultertaste.", "LB / L1 = bouton gauche. RB / R1 = bouton droit.", "LB / L1 = botón izquierdo. RB / R1 = botón derecho.", "LB / L1 = dorsale sinistro. RB / R1 = dorsale destro."}},
    {{"Right shoulder (RB / R1)", "Rechte Schultertaste (RB / R1)", "Bouton droit (RB / R1)", "Botón derecho (RB / R1)", "Dorsale destro (RB / R1)"}},
    {{"Press a keyboard key.", "Eine Taste drücken.", "Appuyez sur une touche.", "Pulsa una tecla.", "Premi un tasto."}},
    {{"Replaces the gamepad on this port. F10 opens settings.", "Ersetzt das Gamepad an diesem Port. F10 öffnet die Einstellungen.", "Remplace la manette sur ce port. F10 ouvre les réglages.", "Sustituye al mando en este puerto. F10 abre los ajustes.", "Sostituisce il gamepad su questa porta. F10 apre le impostazioni."}},
    {{"Pick the controller type or remap buttons in the launcher's Controls page.", "Controller-Typ oder Tastenbelegung auf der Steuerungsseite des Launchers ändern.", "Choisissez le type de manette ou remappez les boutons dans la page Contrôles du lanceur.", "Elige el tipo de mando o reasigna botones en la página Controles del lanzador.", "Scegli il tipo di controller o rimappa i tasti nella pagina Controlli del launcher."}},
    {{"External media is playing; game music is muted.", "Externe Medien laufen; die Spielmusik ist stumm.", "Un média externe est en lecture ; la musique du jeu est coupée.", "Se reproduce un medio externo; la música del juego está silenciada.", "È in riproduzione un media esterno; la musica del gioco è silenziata."}},
    {{"No external media is currently playing.", "Derzeit laufen keine externen Medien.", "Aucun média externe n'est en lecture.", "No se reproduce ningún medio externo.", "Nessun media esterno in riproduzione."}},
    {{"Original 4:3", "Original 4:3", "Original 4:3", "Original 4:3", "Originale 4:3"}},
    {{"Fill Window", "Fenster füllen", "Remplir la fenêtre", "Llenar la ventana", "Riempi la finestra"}},
    {{"Cinematic 2.39:1", "Kinoformat 2.39:1", "Cinéma 2.39:1", "Cinemático 2.39:1", "Cinematografico 2.39:1"}},
    {{"Auto (screen size)", "Automatisch (Bildschirmgröße)", "Auto (taille de l'écran)", "Auto (tamaño de pantalla)", "Auto (dimensione schermo)"}},
    {{"Custom", "Benutzerdefiniert", "Personnalisé", "Personalizado", "Personalizzato"}},
    {{"Switching between 4:3 and widescreen takes effect after a restart.", "Der Wechsel zwischen 4:3 und Breitbild gilt nach einem Neustart.", "Le passage entre 4:3 et écran large prend effet après un redémarrage.", "El cambio entre 4:3 y panorámico se aplica tras reiniciar.", "Il passaggio tra 4:3 e widescreen ha effetto dopo il riavvio."}},
    {{"Not scanning", "Keine Suche", "Pas de recherche", "Sin buscar", "Nessuna ricerca"}},
    {{"Menu language", "Menüsprache", "Langue du menu", "Idioma del menú", "Lingua del menu"}},
    {{"Game language", "Spielsprache", "Langue du jeu", "Idioma del juego", "Lingua del gioco"}},
    {{"Takes effect after restarting the game.", "Wird nach einem Neustart des Spiels wirksam.", "Prend effet après le redémarrage du jeu.", "Se aplica al reiniciar el juego.", "Ha effetto dopo il riavvio del gioco."}},
    {{"Mouse acts as the Wii pointer", "Maus steuert den Wii-Zeiger", "La souris sert de pointeur Wii", "El ratón funciona como puntero Wii", "Il mouse funziona da puntatore Wii"}},
    {{"Moving the mouse over the game aims Tippi's pointer, and a click presses A.", "Mausbewegung zielt mit Tippis Zeiger, ein Klick drückt A.", "Bouger la souris sur le jeu vise avec le pointeur de Tippi, un clic appuie sur A.", "Mover el ratón sobre el juego apunta con el puntero de Tippi y un clic pulsa A.", "Muovere il mouse sul gioco punta con il puntatore di Tippi, un clic preme A."}},
    {{"Rooms", "Räume", "Salles", "Salas", "Stanze"}},
};

// Debug menu text in the game's language (falls back to the English text itself).
const char* Tr(const char* en);

int g_debugLanguage = -1;
int g_debugLanguage_ui = 0;   // -1: follow the game's language, else 0 en, 1 de, 2 fr, 3 es, 4 it (set in the Debug menu)
int DebugLanguageIndex();

const char* Tr(const char* en) {
    const int lang = DebugLanguageIndex();
    for (const auto& row : kDebugText)
        if (std::strcmp(row.text[0], en) == 0) return row.text[lang];
    return en;
}

int DebugLanguageIndex() {
    if (g_debugLanguage >= 0) return g_debugLanguage;
    switch (RuntimeConfigFile::Language()) {
    case 2: return 1;
    case 3: return 2;
    case 4: return 3;
    case 5: return 4;
    default: return 0;
    }
}

// Every ImGui text call of this file goes through ImT, which looks the text up in the translation table
// (the English text itself when there is no entry), so a missing translation never hides anything.
namespace ImT {
template <class... A> bool Button(const char* l, A&&... a) { return ImGui::Button(Tr(l), std::forward<A>(a)...); }
template <class... A> bool SmallButton(const char* l, A&&... a) { return ImGui::SmallButton(Tr(l), std::forward<A>(a)...); }
template <class... A> bool Checkbox(const char* l, A&&... a) { return ImGui::Checkbox(Tr(l), std::forward<A>(a)...); }
template <class... A> bool RadioButton(const char* l, A&&... a) { return ImGui::RadioButton(Tr(l), std::forward<A>(a)...); }
template <class... A> bool SliderInt(const char* l, A&&... a) { return ImGui::SliderInt(Tr(l), std::forward<A>(a)...); }
template <class... A> bool SliderFloat(const char* l, A&&... a) { return ImGui::SliderFloat(Tr(l), std::forward<A>(a)...); }
template <class... A> bool Selectable(const char* l, A&&... a) { return ImGui::Selectable(Tr(l), std::forward<A>(a)...); }
template <class... A> bool MenuItem(const char* l, A&&... a) { return ImGui::MenuItem(Tr(l), std::forward<A>(a)...); }
template <class... A> bool InputInt(const char* l, A&&... a) { return ImGui::InputInt(Tr(l), std::forward<A>(a)...); }
template <class... A> bool InputText(const char* l, A&&... a) { return ImGui::InputText(Tr(l), std::forward<A>(a)...); }
inline bool InputTextWithHint(const char* l, const char* hint, char* buf, size_t size, ImGuiInputTextFlags f = 0) {
    return ImGui::InputTextWithHint(Tr(l), Tr(hint), buf, size, f);
}
inline bool BeginMenu(const char* l, bool enabled = true) { return ImGui::BeginMenu(Tr(l), enabled); }
inline bool BeginCombo(const char* l, const char* preview, ImGuiComboFlags f = 0) { return ImGui::BeginCombo(Tr(l), Tr(preview), f); }
inline void SeparatorText(const char* l) { ImGui::SeparatorText(Tr(l)); }
template <class... A> void Text(const char* f, A&&... a) { ImGui::Text(Tr(f), std::forward<A>(a)...); }
template <class... A> void TextDisabled(const char* f, A&&... a) { ImGui::TextDisabled(Tr(f), std::forward<A>(a)...); }
template <class... A> void TextWrapped(const char* f, A&&... a) { ImGui::TextWrapped(Tr(f), std::forward<A>(a)...); }
template <class... A> void BulletText(const char* f, A&&... a) { ImGui::BulletText(Tr(f), std::forward<A>(a)...); }
template <class... A> void SetTooltip(const char* f, A&&... a) { ImGui::SetTooltip(Tr(f), std::forward<A>(a)...); }
inline void TextUnformatted(const char* t, const char* end = nullptr) { ImGui::TextUnformatted(end ? t : Tr(t), end); }
inline bool Combo(const char* l, int* cur, const char* const items[], int n, int height = -1) {
    std::vector<const char*> translated;
    for (int i = 0; i < n; ++i) translated.push_back(Tr(items[i]));
    return ImGui::Combo(Tr(l), cur, translated.data(), n, height);
}
inline bool Combo(const char* l, int* cur, const char* zeroSeparated, int height = -1) { return ImGui::Combo(Tr(l), cur, zeroSeparated, height); }
}  // namespace ImT


const char* GraphicsApiDisplayName() {
    switch (aurora_get_backend()) {
    case BACKEND_D3D11: return "Direct3D 11";
    case BACKEND_D3D12: return "Direct3D 12";
    case BACKEND_METAL: return "Metal";
    case BACKEND_VULKAN: return "Vulkan";
    case BACKEND_OPENGL: return "OpenGL";
    case BACKEND_OPENGLES: return "OpenGL ES";
    case BACKEND_WEBGPU: return "WebGPU";
    case BACKEND_NULL: return "Null";
    case BACKEND_AUTO: return "Automatic";
    }
    return "Unknown";
}

bool g_topBarVisible = false;

// Whether the Options menu is open (its state lives with the Options block
// below); forward-declared so OverlayMenuVisible can report it.
bool OptionsMenuVisible();

// The one visibility source every reader below shares: on Switch the
// Options menu is the port's only menu, so it reports through here, and
// the guest pad block (spm_settings_menu_open) holds while it is open.
// Elsewhere it is the bar's own flag.
bool OverlayMenuVisible() {
#if SPM_PORT_UI
    return OptionsMenuVisible();
#else
    return g_topBarVisible;
#endif
}
bool g_exitPromptOpen = false;
using Clock = std::chrono::steady_clock;
// Options menu state (the menu itself is drawn further down, DrawOptionsMenu).
enum : uint32_t {
    kOptLeft = 1, kOptRight = 2, kOptUp = 4, kOptDown = 8, kOptConfirm = 16, kOptBack = 32,
    kOptPrevTab = 64, kOptNextTab = 128
};
std::atomic<uint32_t> g_optEvents{0};
std::atomic<bool> g_optToggleRequest{false};
bool g_optOpen = false;
int g_optTab = 0, g_optRow = 0;
#if SPM_TOUCH_UI
int g_optTouchTab = -1, g_optTouchRow = -2;  // what the touch page was last scrolled to show
#endif
bool g_optQuitPrompt = false;
int g_optQuitChoice = 1;          // 0 Quit, 1 Cancel
bool g_optResetPrompt = false;
int g_optResetChoice = 1;         // 0 Reset, 1 Cancel
uint32_t g_optPrevHold = 0, g_optSuppress = 0;
Clock::time_point g_optLastToggle{}, g_optOpenedAt{};
std::array<Clock::time_point, 4> g_optRepeatAt{};
#if SPM_PORT_UI
// Clear shader cache (Developer page) is a two-press action, because one press used to arm a
// full recompile at the next launch with nothing on screen saying so. 0: idle, the next press
// arms. 1: armed, a second press on the same still-selected row executes. 2: executed, the
// sentinel is written and the value column says "Armed for next launch" until this process
// ends (the cache clear itself happens in shaders_init at that launch, so nothing here needs
// to clear the state). Moving the selection or closing the menu drops state 1 back to 0.
int g_clearCacheState = 0;
int g_clearCacheArmTab = -1, g_clearCacheArmRow = -1;
#endif

bool OptionsMenuVisible() { return g_optOpen; }

// Faster menus / loading.
bool g_fasterMenus = RuntimeConfigFile::FasterMenus(true);
bool g_saveAnywhere = RuntimeConfigFile::SaveAnywhere(true);
// What the swap buttons, L3 and R3 do until the player picks: the ring on a touch screen, where a button that
// cycles with one hero and no Pixl yet looks dead (Dec 27 hands-on); straight cycling elsewhere.
#if SPM_TOUCH_UI
constexpr bool kRadialByDefault = true;
#else
constexpr bool kRadialByDefault = false;
#endif
bool g_stickClickRadial = RuntimeConfigFile::StickClickRadial(kRadialByDefault);
// Options > Cheats (this session only) and Options > Controls captures.
bool g_cheatHp = false, g_cheatCoins = false;
bool g_cheatFlip = false, g_cheatTokens = false;
int g_warpGroup = 0, g_warpRoom = 0;
int g_optPadCapture = -1;            // controller row waiting for a button, or -1
uint32_t g_appliedSpeed = 1;
void RequestOptionsToggle();
bool g_rumbleEnabled = RuntimeConfigFile::RumbleEnabled(true);
int g_controllerPort = 0;
#if SPM_PORT_UI
float g_resolutionScale = RuntimeConfigFile::ResolutionMultiplier(1.5f);
#else
float g_resolutionScale = RuntimeConfigFile::ResolutionMultiplier(1.0f);
#endif
int g_audioVolumePercent = static_cast<int>(std::lround(RuntimeConfigFile::AudioVolume(1.0f) * 100.0f));
int g_musicVolumePercent = static_cast<int>(std::lround(RuntimeConfigFile::MusicVolume(1.0f) * 100.0f));
int g_soundEffectsVolumePercent =
    static_cast<int>(std::lround(RuntimeConfigFile::SoundEffectsVolume(1.0f) * 100.0f));
int g_uiVolumePercent = static_cast<int>(std::lround(RuntimeConfigFile::UiVolume(1.0f) * 100.0f));
int g_voicesVolumePercent = static_cast<int>(std::lround(RuntimeConfigFile::VoicesVolume(1.0f) * 100.0f));
bool g_audioMuted = RuntimeConfigFile::AudioMuted(false);
int32_t g_muteHotkey = RuntimeConfigFile::MuteHotkey(SDL_SCANCODE_BACKSLASH);
bool g_audioMixWorker = RuntimeConfigFile::AudioMixWorkerEnabled(true);
bool g_attenuateMusicWhenMediaPlays = RuntimeConfigFile::AttenuateMusicWhenMediaPlays(false);
int g_frameInterpolationMode = [] {
    switch (RuntimeConfigFile::FrameInterpolationFps(0)) {
    case 120:
    case 180:  // this game tops out at 120 (the user's call): older 180 / 240 settings come in as 120
    case 240:
        return 1;
    default:
        return 0;
    }
}();
int g_displayMode = [] {
    const std::string mode = RuntimeConfigFile::DisplayMode("borderless");
    if (mode == "borderless") {
        return static_cast<int>(AURORA_DISPLAY_MODE_BORDERLESS);
    }
    if (mode == "exclusive") {
        return static_cast<int>(AURORA_DISPLAY_MODE_EXCLUSIVE);
    }
    return static_cast<int>(AURORA_DISPLAY_MODE_WINDOWED);
}();
bool g_skipUnreadyPipelines = RuntimeConfigFile::SkipUnreadyPipelines(true);
bool g_disableCopyFilter = RuntimeConfigFile::DisableCopyFilter(true);
#if SPM_PORT_UI
int g_crtFilter = RuntimeConfigFile::CrtFilter(0);
int g_crtVignette = RuntimeConfigFile::CrtVignette(0);
#endif
bool g_showFps = RuntimeConfigFile::ShowFps(false);  // off unless turned on
bool g_frameGraph = RuntimeConfigFile::FrameGraph(false);
std::atomic<bool> g_vsync{RuntimeConfigFile::VSync(true)};  // default on: no tearing
#if defined(__APPLE__)
bool g_metalFxSpatialUpscaling = RuntimeConfigFile::MetalFxSpatialUpscaling(false);
#endif
uint32_t g_disabledPostProcessingPaths = RuntimeConfigFile::DisabledPostProcessingPaths(0);
std::array<int32_t, PAD_MAX_CONTROLLERS> g_configuredControllerIndices = [] {
    std::array<int32_t, PAD_MAX_CONTROLLERS> indices{};
    indices.fill(std::numeric_limits<int32_t>::min());
    return indices;
}();

using ControllerNames::kNativeButtons;
using ControllerNames::NativeButtonItem;
constexpr const auto& kControllerButtons = ControllerNames::kGameCubeButtons;

// Classic Controller Pro layout, indexed like kControllerButtons: the SNES-style
// diamond (A right, B bottom, X top, Y left) with digital bumpers driving the GC
// triggers and Z on Back/Select (the same home the NSO GC default gives it).
constexpr std::array<const char*, PAD_BUTTON_COUNT> kClassicProPreset = {
    "east",           // A
    "south",          // B
    "north",          // X
    "west",           // Y
    "start",          // Start
    "back",           // Z
    "left_shoulder",  // L
    "right_shoulder", // R
    "dpad_up", "dpad_down", "dpad_left", "dpad_right",
};

// PlayStation layout: bumpers drive the GC triggers, Z moves to Create/Share.
constexpr std::array<const char*, PAD_BUTTON_COUNT> kPlayStationPreset = {
    "south", "east", "west", "north", "start", "back",
    "left_shoulder", "right_shoulder",
    "dpad_up", "dpad_down", "dpad_left", "dpad_right",
};

struct ResolutionItem {
    const char* label;
    float scale;
};

using Clock = std::chrono::steady_clock;

constexpr auto kCursorAutoHideDelay = std::chrono::seconds(5);
Clock::time_point g_lastMouseActivity{Clock::now()};
bool g_cursorHidden = false;

constexpr std::array<std::string_view, 3> kDisplayModeConfigNames = {
    "windowed", "borderless", "exclusive",
};

uint64_t g_presentedFrame = 0;
std::atomic_bool g_strapInputAccepted = false;
std::atomic_uint64_t g_startupDismissFrame = UINT64_MAX;
constexpr uint64_t kStrapTransitionCoverFrames = 60;
// The title card holds for a static few seconds before the press prompt can show, so
// the arrival reads as a deliberate loading beat instead of
// landing whenever the boot sequence happens to finish. A floor only: on a slow boot the
// shader and sequence terms keep the cover up longer anyway, and an early press is still
// accepted underneath, so the hold never makes the player wait past it.
// The phone's cover has no card to read and starts by itself, so it holds for nothing.
constexpr uint64_t kTitleCardMinHoldFrames = SPM_TOUCH_UI ? 0 : 180;
std::atomic_bool g_bootShadersReady = false;
bool g_bootShaderNotice = false;
Clock::time_point g_bootShaderWaitStart{};
constexpr uint32_t kBootShaderNoticeThreshold = 100;
constexpr auto kBootShaderWaitLimit = std::chrono::minutes(3);

// Render heights: 1x is 480 lines in every aspect (DisplaySettings), the width follows the aspect.
constexpr std::array<ResolutionItem, 12> kResolutions = {{
    {"Auto (screen size)", 0.0f}, {"0.5x (240p)", 0.5f}, {"0.75x (360p)", 0.75f}, {"1x (480p)", 1.0f},
    {"1.5x (720p)", 1.5f}, {"2x (960p)", 2.0f}, {"2.25x (1080p)", 2.25f}, {"3x (1440p)", 3.0f},
    {"4x (1920p)", 4.0f}, {"4.5x (4K)", 4.5f}, {"6x (2880p)", 6.0f}, {"8x (3840p)", 8.0f},
}};

struct AspectItem {
    const char* label;
    int32_t mode;
};
constexpr std::array<AspectItem, 4> kAspects = {{
    {"Original 4:3", DisplaySettings::kAspect4x3},
    {"16:9", DisplaySettings::kAspect16x9},
#if SPM_TOUCH_UI
    {"Fill screen", DisplaySettings::kAspectFill},
#else
    {"Fill Window", DisplaySettings::kAspectFill},
#endif
    {"Cinematic 2.39:1", DisplaySettings::kAspectCinematic},
}};

constexpr std::array<uint32_t, 4> kFrameInterpolationTargetFps{0, 120, 180, 240};

bool IsHighResolutionScale(float scale) {
    return std::fabs(scale - 6.0f) < 0.001f || std::fabs(scale - 8.0f) < 0.001f;
}

bool IsHighFrameRateMode() {
    return kFrameInterpolationTargetFps[static_cast<size_t>(g_frameInterpolationMode)] > 60;
}

void SetResolutionScale(float scale) {
    g_resolutionScale = scale;
    DisplaySettings::Settings settings = DisplaySettings::Latest();
    settings.renderScale = scale;
    DisplaySettings::Request(settings);
    RuntimeConfigFile::SetResolutionMultiplier(scale);
}

void SetAspectMode(int32_t mode) {
    DisplaySettings::Settings settings = DisplaySettings::Latest();
    settings.aspect = mode;
    DisplaySettings::Request(settings);
    RuntimeConfigFile::SetAspectMode(mode);
}

void LimitResolutionForFrameRate() {
    if (IsHighFrameRateMode() && IsHighResolutionScale(g_resolutionScale)) {
        SetResolutionScale(4.0f);
    }
}

using ControllerNames::FindNativeButton;

uint32_t ConfiguredNativeButton(const NativeButtonItem& item, const std::string& token) {
    if (!PADIsAxisButton(item.nativeButton)) return item.nativeButton;
    const size_t separator = token.find('@');
    if (separator == std::string::npos) return item.nativeButton;
    uint32_t threshold = 0;
    const char* end = token.data() + token.size();
    const auto parsed = std::from_chars(token.data() + separator + 1, end, threshold);
    if (parsed.ec != std::errc{} || parsed.ptr != end || threshold < 1 || threshold > 100)
        return item.nativeButton;
    return PADAxisButtonIdentity(item.nativeButton) | (threshold << 8);
}

struct ControllerBindingPair {
    std::string primary;
    std::string secondary;
};


// Config values hold up to two comma-separated button names ("dpad_up" or
// "dpad_up,left_shoulder"); pressing either one counts as the GC button.
ControllerBindingPair SplitControllerBinding(const std::string& value) {
    const size_t comma = value.find(',');
    if (comma == std::string::npos) {
        return {ControllerNames::TrimToken(value), {}};
    }
    return {ControllerNames::TrimToken(value.substr(0, comma)), ControllerNames::TrimToken(value.substr(comma + 1))};
}

using ControllerNames::NativeButtonForValue;

std::string NativeBindingConfig(uint32_t binding) {
    std::string value = NativeButtonForValue(binding).configName;
    if (PADIsAxisButton(binding)) value += '@' + std::to_string(PADAxisButtonThreshold(binding));
    return value;
}


void SetTopBarVisible(bool visible) {
#if SPM_PORT_UI
    // Switch has no top bar and no shell anymore: the Options menu is the
    // port's only menu, toggled through RequestOptionsToggle, and the flag
    // stays false for the bar's own (unreached) drawing code below.
    (void)visible;
#else
    if (g_topBarVisible == visible) {
        return;
    }
    g_topBarVisible = visible;
#endif
}

void ApplyConfiguredMappings() {
    for (uint32_t port = 0; port < PAD_MAX_CONTROLLERS; ++port) {
        const int32_t controllerIndex = PADGetIndexForPort(port);
        if (controllerIndex == g_configuredControllerIndices[port]) {
            continue;
        }
        g_configuredControllerIndices[port] = controllerIndex;
        if (controllerIndex < 0) {
            continue;
        }
        // The [controller] bindings are positional and shared by every port, so
        // they describe whatever pad the user set them up with (usually an Xbox
        // layout: a = south). A Wii U Pro Controller has a fixed, known layout
        // (A on the east position) that aurora already maps by name; applying
        // the shared bindings on top swaps A/B and X/Y. (Wii Remotes with any
        // extension never reach the PAD layer: the game reads them through KPAD.)
        if (WiiRemoteInput::KindForPort(port) == WiiRemoteInput::Kind::WiiUPro) {
            continue;
        }

        uint32_t count = 0;
        if (PADGetButtonMappings(port, &count) == nullptr || count != PAD_BUTTON_COUNT) {
            continue;
        }
        for (size_t i = 0; i < kControllerButtons.size(); ++i) {
            const auto& configured = RuntimeConfigFile::ControllerButton(i);
            if (!configured) {
                continue;
            }
            const ControllerBindingPair binding = SplitControllerBinding(*configured);
            if (const NativeButtonItem* native = FindNativeButton(binding.primary)) {
                PADSetButtonMapping(port, PADButtonMapping{ConfiguredNativeButton(*native, binding.primary), kControllerButtons[i].padButton});
            } else {
                RT_LOG(RT_TAG_CONFIG) << "Unknown controller." << kControllerButtons[i].configKey
                          << " button '" << binding.primary << "'" << std::endl;
            }
            uint32_t altNative = PAD_NATIVE_BUTTON_INVALID;
            if (!binding.secondary.empty()) {
                if (const NativeButtonItem* native = FindNativeButton(binding.secondary)) {
                    altNative = ConfiguredNativeButton(*native, binding.secondary);
                } else {
                    RT_LOG(RT_TAG_CONFIG) << "Unknown controller." << kControllerButtons[i].configKey
                              << " secondary button '" << binding.secondary << "'" << std::endl;
                }
            }
            PADSetAltButtonMapping(port, PADButtonMapping{altNative, kControllerButtons[i].padButton});
        }
    }
}

bool g_wiiRemotesEnabled = RuntimeConfigFile::WiiRemotesEnabled(true);
bool g_wiiContinuousScan = RuntimeConfigFile::WiiContinuousScanEnabled(false);

// Accelerometer readout and zero-point calibration for a bare remote / remote + Nunchuk.
void DrawWiiRemoteAccelerometer(uint32_t port) {
    ImT::SeparatorText("Accelerometer");
    float sdlG[3] = {};
    float kpad[3] = {};
    if (WiiRemoteInput::ReadAccelDebug(port, sdlG, kpad)) {
        ImT::Text("KPAD acc: x %+.2f  y %+.2f  z %+.2f g", kpad[0], kpad[1], kpad[2]);
        ImT::TextDisabled("Flat, buttons up: (0, -1, 0). Sideways as a wheel: (1, 0, 0); z follows the turn.");
    } else {
        ImT::TextDisabled("No accelerometer data yet.");
    }
    // SDL's read of the remote's calibration block often times out over Bluetooth
    // and it falls back to a nominal zero point, leaving a small per-axis bias;
    // measured here with the remote at rest.
    if (WiiRemoteInput::IsAccelCalibrating()) {
        ImGui::ProgressBar(WiiRemoteInput::AccelCalibrationProgress(), ImVec2(220.0f, 0.0f), "Hold still...");
    } else if (ImT::Button("Calibrate (remote lying flat, buttons up)")) {
        WiiRemoteInput::StartAccelCalibration(port);
    }
    if (ImGui::IsItemHovered()) {
        ImT::SetTooltip("Put the remote down on a flat surface with the buttons facing up and do not touch it\n"
                          "for about two seconds. Corrects the steering offset of a remote held sideways.");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!RuntimeConfigFile::HasWiiAccelOffset() || WiiRemoteInput::IsAccelCalibrating());
    if (ImT::Button("Clear calibration")) {
        WiiRemoteInput::ClearAccelCalibration();
    }
    ImGui::EndDisabled();
    if (const char* message = WiiRemoteInput::AccelCalibrationMessage()) {
        ImT::TextWrapped("%s", message);
    } else if (RuntimeConfigFile::HasWiiAccelOffset()) {
        const std::array<double, 3> offset = RuntimeConfigFile::WiiAccelOffset();
        ImT::TextDisabled("Stored offset: x %+.3f  y %+.3f  z %+.3f g", offset[0], offset[1], offset[2]);
    } else {
        ImT::TextDisabled("Not calibrated (using SDL's zero point; see console.log for \"fallback accelerometer calibration\").");
    }
}

// Wii Remotes (Bluetooth) menu: driver switch, pairing help, continuous scanning and the port's controller kind.
void DrawWiiRemoteSettings(uint32_t selectedGamePort) {
    if (!ImT::BeginMenu("Wii Remotes (Bluetooth)")) {
        return;
    }
    if (ImT::Checkbox("Use Wii Remotes / Wii U Pro Controllers", &g_wiiRemotesEnabled)) {
        RuntimeConfigFile::SetWiiRemotesEnabled(g_wiiRemotesEnabled);
    }
    if (ImGui::IsItemHovered()) {
        ImT::SetTooltip("Takes effect on the next launch. Turn this off if you use a Mayflash DolphinBar.");
    }
    ImT::TextDisabled("Pairing: Windows Settings > Bluetooth > Add device, then press 1+2");
    ImT::TextDisabled("(or the red SYNC button) on the remote. Leave the PIN empty.");
    ImT::TextDisabled("A remote that was paired before also needs to be turned on with 1+2/SYNC.");
    if (ImT::Checkbox("Keep scanning for Wii Remotes (like Dolphin's Continuous Scanning)",
                        &g_wiiContinuousScan)) {
        RuntimeConfigFile::SetWiiContinuousScanEnabled(g_wiiContinuousScan);
    }
    if (ImGui::IsItemHovered()) {
        ImT::SetTooltip("While no Wii controller is connected, re-check Bluetooth every 2 seconds so a\n"
                          "remote that dropped out (\"Communications with the controller have been\n"
                          "interrupted\") or was turned on after launch comes back by itself.");
    }
    // The driver hint is only read at launch, so a rescan after the user turned
    // the setting off would still re-enumerate Wii devices in this session.
    ImGui::BeginDisabled(!g_wiiRemotesEnabled);
    if (ImT::Button("Rescan now")) {
        WiiRemoteInput::RescanNow();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (WiiRemoteInput::IsScanning()) {
        ImT::TextDisabled("Scanning... (%u so far) - press 1+2 on the remote", WiiRemoteInput::ScanCount());
    } else {
        ImT::TextDisabled("Not scanning");
    }
    ImGui::Separator();

    const WiiRemoteInput::Kind kind = WiiRemoteInput::KindForPort(selectedGamePort);
    ImT::Text("Port %u: %s", static_cast<unsigned>(selectedGamePort + 1), WiiRemoteInput::KindLabel(kind));
    if (kind == WiiRemoteInput::Kind::RemoteWithClassic) {
        WiiRemoteInput::KpadSample sample;
        if (WiiRemoteInput::ReadKpadSample(selectedGamePort, sample)) {
            // WPAD_CL_BUTTON_* bits, in the game's own layout (no mapping involved).
            const auto held = [&](uint32_t bit, const char* on, const char* off) { return (sample.clHold & bit) ? on : off; };
            ImT::Text("Classic: %s %s %s %s  %s %s  %s %s  %s %s  %s %s %s %s", held(0x0010, "A", "a"),
                        held(0x0040, "B", "b"), held(0x0008, "X", "x"), held(0x0020, "Y", "y"), held(0x2000, "L", "l"),
                        held(0x0200, "R", "r"), held(0x0080, "ZL", "zl"), held(0x0004, "ZR", "zr"),
                        held(0x0400, "PLUS", "plus"), held(0x1000, "MINUS", "minus"), held(0x0001, "UP", "up"),
                        held(0x4000, "DOWN", "down"), held(0x0002, "LEFT", "left"), held(0x8000, "RIGHT", "right"));
            ImT::Text("Sticks: L %+.2f %+.2f (WPAD %+d %+d)  R %+.2f %+.2f (WPAD %+d %+d)", sample.clLStick[0],
                        sample.clLStick[1], static_cast<int>(sample.clLStickRaw[0]),
                        static_cast<int>(sample.clLStickRaw[1]), sample.clRStick[0], sample.clRStick[1],
                        static_cast<int>(sample.clRStickRaw[0]), static_cast<int>(sample.clRStickRaw[1]));
            ImT::TextDisabled("Capitals = held. The game reads this Classic Controller through KPAD, as on the");
            ImT::TextDisabled("console: its buttons mean what the game says they mean, no mapping applies.");
        }
    }
    if (kind == WiiRemoteInput::Kind::WiiUPro) {
        if (SDL_Gamepad* gamepad = SDL_GetGamepadFromPlayerIndex(static_cast<int>(selectedGamePort))) {
            // SDL's Wii driver posts the D-pad as joystick buttons 11-14 (the
            // SDL_GAMEPAD_BUTTON_DPAD_* values) while its default HIDAPI mapping
            // expects a hat, so SDL_GetGamepadButton never sees them; read the
            // joystick directly, like the fallback in aurora's PADRead does.
            SDL_Joystick* joystick = SDL_GetGamepadJoystick(gamepad);
            const auto rawButton = [&](int index) {
                return joystick != nullptr && SDL_GetJoystickButton(joystick, index);
            };
            ImT::Text("Raw D-pad: %s %s %s %s", rawButton(SDL_GAMEPAD_BUTTON_DPAD_UP) ? "UP" : "up",
                        rawButton(SDL_GAMEPAD_BUTTON_DPAD_DOWN) ? "DOWN" : "down",
                        rawButton(SDL_GAMEPAD_BUTTON_DPAD_LEFT) ? "LEFT" : "left",
                        rawButton(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) ? "RIGHT" : "right");
            ImT::Text("Raw face buttons: %s %s %s %s", rawButton(SDL_GAMEPAD_BUTTON_EAST) ? "A" : "a",
                        rawButton(SDL_GAMEPAD_BUTTON_SOUTH) ? "B" : "b", rawButton(SDL_GAMEPAD_BUTTON_NORTH) ? "X" : "x",
                        rawButton(SDL_GAMEPAD_BUTTON_WEST) ? "Y" : "y");
            ImT::Text("Raw ZL/ZR: %d / %d (pressed above 0)",
                        SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER),
                        SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
            ImT::TextDisabled("Capitals = held. If a button never turns to capitals while physically held,");
            ImT::TextDisabled("that press is not reaching SDL at all (a driver-level issue, not a mapping one).");
            ImT::TextDisabled("This pad uses Nintendo's own layout (a/b/x/y as labelled); the shared");
            ImT::TextDisabled("button mapping above does not apply to it.");
        }
    }
    if (kind == WiiRemoteInput::Kind::Remote || kind == WiiRemoteInput::Kind::RemoteWithNunchuk ||
        kind == WiiRemoteInput::Kind::RemoteWithClassic) {
        DrawWiiRemoteAccelerometer(selectedGamePort);
    }

    ImGui::EndMenu();
}

const char* KeyBindingName(int scancode) {
    switch (scancode) {
    case PAD_KEY_MOUSE_LEFT: return "Mouse left";
    case PAD_KEY_MOUSE_RIGHT: return "Mouse right";
    case PAD_KEY_MOUSE_MIDDLE: return "Mouse middle";
    case PAD_KEY_MOUSE_X1: return "Mouse side 1";
    case PAD_KEY_MOUSE_X2: return "Mouse side 2";
    case PAD_KEY_INVALID: return "Unmapped";
    default:
        return scancode >= 0 && scancode < SDL_SCANCODE_COUNT
            ? SDL_GetScancodeName(static_cast<SDL_Scancode>(scancode)) : "Unknown";
    }
}

enum class RebindKind { KeyboardButton, KeyboardAxis, Controller, MuteHotkey, Gamepad };
struct RebindState {
    bool active = false;
    bool openPopup = false;
    RebindKind kind{};
    uint32_t port = 0;
    uint16_t target = 0;
    bool secondary = false;
    SDL_JoystickID instance = 0;
    Clock::time_point deadline{};
    std::string label;
    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    uint32_t mouse = 0;
    std::array<bool, SDL_GAMEPAD_BUTTON_COUNT> buttons{};
    std::array<bool, SDL_GAMEPAD_AXIS_COUNT> axesReady{};
} g_rebind;

// ---- Player 1's gamepad table ([gamepad] in Config.toml) -------------------
// The Options > Controls block at the bottom of this file edits it (Switch
// only; on PC the launcher owns the table). It is the table player 1's input
// is actually built from (virtual_remote's GamepadIntent); the Controller
// rows of the same page remap the PAD route, which serves players 2-4 in
// this game. The capture reuses this page's rebind machinery (the g_rebind
// snapshot and the PollOptionsCapture poll); only the completion differs:
// the captured button or axis becomes a [gamepad] grammar name, written
// through RuntimeConfigFile::SetGamepadBinding and live-applied through
// VirtualRemote::ReloadPadLayouts. The binding helpers mirror the ones the
// Switch settings menu's Controls tab used for the same table.
int g_optGamepadCapture = -1;  // gamepad cell (action * 4 + slot) waiting for an input, or -1
int g_optGamepadCol = 0;       // the gamepad table's focused cell (a third cell only where a third input exists)

// Display names for the [gamepad] actions. The config grammar keeps the inherited keys
// ("run", "a", "plus", "minus"), but the menu names what each input actually does in SPM:
// Wii 1 uses a Pixl and cancels, Wii A flips and works Tippi, Plus opens the pause menu and
// Minus opens the game's Controls screen.
const char* const kGamepadActionLabels[] = {
    "Move up", "Move down", "Move left", "Move right", "Jump / Confirm", "Use a Pixl / Cancel", "Flip / Use Tippi",
    "Shake", "Tilt left", "Tilt right", "Pause menu", "Controls screen",
};

std::vector<std::string> SplitBindingNames(const std::string& text) {
    std::vector<std::string> names;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t comma = text.find(',', start);
        std::string name = text.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        const size_t first = name.find_first_not_of(" \t");
        const size_t last = name.find_last_not_of(" \t");
        name = first == std::string::npos ? "" : name.substr(first, last - first + 1);
        if (!name.empty()) names.push_back(name);
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return names;
}

// The inputs an action currently answers to: the config value when one is
// saved, the parser's built-in defaults when the key is absent. A saved
// "none" (VirtualRemote::kPadUnboundValue) is a deliberate unbind: the
// action answers to nothing, never to the defaults an absent key brings.
std::vector<std::string> GamepadBindingNames(int style, int action) {
    const char* styleName = VirtualRemote::PadStyleName(style);
    const char* actionKey = VirtualRemote::PadActionKey(action);
    if (styleName == nullptr || actionKey == nullptr) return {};
    const std::string custom = RuntimeConfigFile::GamepadBinding(std::string(styleName) + "_" + actionKey);
    if (custom.empty()) {
        const char* fallback = VirtualRemote::PadDefaultBinding(style, action);
        return SplitBindingNames(fallback != nullptr ? fallback : "");
    }
    std::vector<std::string> names = SplitBindingNames(custom);
    // Drop the unbound word wherever it sits, so it is never drawn as a
    // button (the Controls panel and the prompt compositor read this list).
    names.erase(std::remove(names.begin(), names.end(), std::string(VirtualRemote::kPadUnboundValue)), names.end());
    // Unknown hand-edited names are dropped by the pad parser, so no
    // surface may draw them as live inputs (controls_model.h).
    return controls_model::ValidOnly(names);
}

void WriteGamepadBindingNames(int style, int action, std::vector<std::string> names) {
    // One entry per input: binding the same input twice keeps the first.
    std::vector<std::string> unique;
    for (const std::string& name : names) {
        if (std::find(unique.begin(), unique.end(), name) == unique.end()) unique.push_back(name);
    }
    std::string joined;
    for (const std::string& name : unique) {
        if (!joined.empty()) joined += ",";
        joined += name;
    }
    // An empty value in the config means "use the defaults", so it cannot
    // say "nothing bound"; the stored word for that is "none"
    // (VirtualRemote::kPadUnboundValue), which no reader can mistake for an
    // input and every reader maps back to zero inputs. (Builds from before
    // the word wrote a lone comma here; that still parses to zero inputs
    // everywhere it did, so files they wrote read the same.)
    if (joined.empty()) joined = VirtualRemote::kPadUnboundValue;
    const char* styleName = VirtualRemote::PadStyleName(style);
    const char* actionKey = VirtualRemote::PadActionKey(action);
    if (styleName == nullptr || actionKey == nullptr) return;
#if defined(__SWITCH__)
    // A fresh Switch Config.toml has no [gamepad] section, so the one-time
    // pad binding migration finds nothing and leaves no stamp. Without one,
    // the first binding written here would look like a pre-fix capture on
    // the next launch and be rotated (A/B and X/Y swapped). This build only
    // ever writes positional names, so mark the file before the first write.
    if (RuntimeConfigFile::GamepadBinding(PadBindingMigration::kStampKey).empty())
        RuntimeConfigFile::SetGamepadBinding(PadBindingMigration::kStampKey, PadBindingMigration::kStampPositional);
#endif
    RuntimeConfigFile::SetGamepadBinding(std::string(styleName) + "_" + actionKey, joined);
}

// The lockout guard (controls_model.h): a binding edit that would leave
// menus without a distinct confirm, a cancel or a pause button is refused
// whole, and the row's help says why. An empty Jump with a bound Flip is
// not a lockout and is allowed; Back wins a shared Confirm/Back press
// (FilterMenuInput), so partial overlap is allowed too.
std::string g_controlsGuardNote;
int g_controlsGuardAction = -1;
std::string g_controlsRepairNote;

controls_model::Bindings BindingsFor(int style) {
    controls_model::Bindings b;
    for (int action = 0; action < 12; ++action) b[size_t(action)] = GamepadBindingNames(style, action);
    return b;
}

bool GuardedWriteGamepadNames(int style, int action, const std::vector<std::string>& names) {
    controls_model::Bindings candidate = BindingsFor(style);
    candidate[size_t(action)] = controls_model::ValidOnly(names);
    const std::string reason = controls_model::LockoutReason(candidate);
    if (!reason.empty()) {
        g_controlsGuardNote = reason;
        g_controlsGuardAction = action;
        return false;
    }
    g_controlsGuardNote.clear();
    g_controlsGuardAction = -1;
    WriteGamepadBindingNames(style, action, candidate[size_t(action)]);
    VirtualRemote::ReloadPadLayouts();
    return true;
}

// Load-time repair of a hand-edited lockout, once per style: minimal
// defaults back (checked against the live config), persisted, and named
// on the Controls page. Deliberate unbinds that are not lockouts stay.
void EnsureControlsUsable(int style) {
    static bool done[3] = {};
    if (style < 0 || style > 2 || done[style]) return;
    done[style] = true;
    controls_model::Bindings b = BindingsFor(style), defaults;
    for (int action = 0; action < 12; ++action) {
        const char* fallback = VirtualRemote::PadDefaultBinding(style, action);
        defaults[size_t(action)] = SplitBindingNames(fallback != nullptr ? fallback : "");
    }
    const controls_model::Bindings before = b;
    const std::string note = controls_model::Repair(b, defaults);
    if (note.empty()) return;
    for (int action = 0; action < 12; ++action)
        if (b[size_t(action)] != before[size_t(action)]) WriteGamepadBindingNames(style, action, b[size_t(action)]);
    VirtualRemote::ReloadPadLayouts();
    g_controlsRepairNote = note;
    std::fprintf(stderr, "[controls] load-time repair, style %d: %s\n", style, note.c_str());
}

// The one hook for the pad's physical form: the shim's HID sample
// (sdl3_shim_gamepad_form), never touch or docking. Unknown and a single
// Joy-Con get the generic picture with no support claim.
enum class ControlsPadForm { Generic, Handheld, Gamepad, JoyDual, SingleJoyCon };
ControlsPadForm ControlsPadFormNow() {
#if defined(__SWITCH__)
    switch (sdl3_shim_gamepad_form()) {
    case SDL3_SHIM_GAMEPAD_FORM_HANDHELD: return ControlsPadForm::Handheld;
    case SDL3_SHIM_GAMEPAD_FORM_FULL_KEY: return ControlsPadForm::Gamepad;
    case SDL3_SHIM_GAMEPAD_FORM_JOY_DUAL: return ControlsPadForm::JoyDual;
    case SDL3_SHIM_GAMEPAD_FORM_JOY_LEFT:
    case SDL3_SHIM_GAMEPAD_FORM_JOY_RIGHT: return ControlsPadForm::SingleJoyCon;
    case SDL3_SHIM_GAMEPAD_FORM_UNKNOWN: break;
    }
#endif
    return ControlsPadForm::Generic;
}

void BindGamepadSlot(int style, int action, int slot, const std::string& name) {
    std::vector<std::string> names = GamepadBindingNames(style, action);
    if (slot < static_cast<int>(names.size()) && names[static_cast<size_t>(slot)] == name) {
        // Pressing the button already in a slot clears that slot: it is the
        // one clear gesture the capture offers, hard to hit by accident, and
        // the only way to unbind short of resetting the whole table. The
        // entries behind it move up, so clearing slot 1 promotes slot 2.
        // Clearing the last entry writes the unbound word ("none") through
        // WriteGamepadBindingNames, so the defaults stay off.
        names.erase(names.begin() + slot);
    } else if (slot < static_cast<int>(names.size())) {
        names[static_cast<size_t>(slot)] = name;
    } else {
        names.push_back(name);  // slot 1 with a shorter list appends as the only entry
    }
    GuardedWriteGamepadNames(style, action, names);
}

// The left stick click during a gamepad capture: the slot goes back to the
// action's built-in binding for that slot, the defaults table's entry at the
// same position. When the default has no entry for the slot, the slot is
// cleared instead (the last entry going writes "none", like a clear). The
// write goes through the same path as a bind, so dedup and the live reload
// behave the same.
void RestoreGamepadSlotDefault(int style, int action, int slot) {
    std::vector<std::string> names = GamepadBindingNames(style, action);
    const char* fallback = VirtualRemote::PadDefaultBinding(style, action);
    const std::vector<std::string> defaults = SplitBindingNames(fallback != nullptr ? fallback : "");
    if (slot < static_cast<int>(defaults.size())) {
        if (slot < static_cast<int>(names.size())) names[static_cast<size_t>(slot)] = defaults[static_cast<size_t>(slot)];
        else names.push_back(defaults[static_cast<size_t>(slot)]);  // an empty list: the default becomes the only entry
    } else if (slot < static_cast<int>(names.size())) {
        names.erase(names.begin() + slot);
    }
    GuardedWriteGamepadNames(style, action, names);
}

void ResetGamepadBindings(int style) {
    for (int action = 0; action < 12; ++action) {
        const char* fallback = VirtualRemote::PadDefaultBinding(style, action);
        WriteGamepadBindingNames(style, action, SplitBindingNames(fallback != nullptr ? fallback : ""));
    }
    VirtualRemote::ReloadPadLayouts();
}

// Friendly names for config inputs, per style. The SDL names are positional
// (a = south, b = east, x = west, y = north), so each style reads them as the
// letters printed at those seats: on the Switch a is B, b is A, x is Y and y
// is X; the shoulders are L and R, the triggers ZL and ZR, back is Minus and
// start is Plus.
std::string GamepadBindingLabel(const std::string& name, int style) {
    std::string base = name;
    char sign = 0;
    if (base.size() > 1 && (base.back() == '+' || base.back() == '-')) {
        sign = base.back();
        base.pop_back();
    }
    if (base == "leftx" || base == "lefty" || base == "rightx" || base == "righty") {
        const bool left = base[0] == 'l';
        const bool horizontal = base.back() == 'x';
        const char* direction = horizontal ? (sign == '-' ? "left" : "right") : (sign == '-' ? "up" : "down");
        return std::string(left ? "Left stick " : "Right stick ") + direction;
    }
    if (base == "lefttrigger") return style == 0 ? "LT" : (style == 1 ? "L2" : "ZL");
    if (base == "righttrigger") return style == 0 ? "RT" : (style == 1 ? "R2" : "ZR");
    if (base == "a") return style == 1 ? "Cross" : (style == 2 ? "B" : "A");
    if (base == "b") return style == 1 ? "Circle" : (style == 2 ? "A" : "B");
    if (base == "x") return style == 1 ? "Square" : (style == 2 ? "Y" : "X");
    if (base == "y") return style == 1 ? "Triangle" : (style == 2 ? "X" : "Y");
    if (base == "back") return style == 0 ? "Back" : (style == 1 ? "Share" : "Minus");
    if (base == "start") return style == 0 ? "Menu" : (style == 1 ? "Options" : "Plus");
    if (base == "guide") return style == 2 ? "Home" : "Guide";
    if (base == "leftstick") return "Left stick click";
    if (base == "rightstick") return "Right stick click";
    if (base == "leftshoulder") return style == 0 ? "LB" : (style == 1 ? "L1" : "L");
    if (base == "rightshoulder") return style == 0 ? "RB" : (style == 1 ? "R1" : "R");
    if (base == "dpup") return "D-pad up";
    if (base == "dpdown") return "D-pad down";
    if (base == "dpleft") return "D-pad left";
    if (base == "dpright") return "D-pad right";
    if (base == "touchpad") return "Touchpad";
    return name;
}

// The Kenney button icons (UserData/button_icons/nintendo/ui/buttons,
// tools/make-button-icons.py), loaded lazily once per style and file and
// shared by the Controls panel and both Options looks. The token map is
// controls_model::ButtonIconFile, the one place that decides which art an
// input gets. Only the Nintendo set ships per-button art, so Xbox and
// PlayStation, a token with no truthful art (misc1, paddles, touchpad) and
// a missing icons folder all come back empty and the caller keeps its text
// label: an icon never replaces a label with nothing, and a missing file is
// only looked for once.
struct ButtonIcon {
    ImTextureID id{};
    float aspect = 1.0f;
};
const ButtonIcon& ButtonIconFor(int style, const std::string& token) {
    static const ButtonIcon kNone;
    if (style != 2) return kNone;  // the generated Switch set alone
    const std::string file = controls_model::ButtonIconFile(token);
    if (file.empty()) return kNone;
    static std::unordered_map<std::string, ButtonIcon> cache;
    const std::string key = std::to_string(style) + "/" + file;
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    ButtonIcon icon;
    const auto path = RuntimeConfigFile::ApplicationDataDirectory() / "button_icons" / "nintendo" / "ui" /
                      "buttons" / (file + ".png");
    uint32_t w = 0, h = 0;
    if (uint8_t* rgba = aurora_load_png_rgba(RuntimeConfigFile::PathToUtf8(path).c_str(), &w, &h)) {
        if (w > 0 && h > 0) {
            icon.id = aurora_imgui_add_texture(w, h, rgba);
            icon.aspect = static_cast<float>(w) / static_cast<float>(h);
        }
        std::free(rgba);
    }
    return cache.emplace(key, icon).first->second;
}
// The ink chip's width at a chip height, or 0 when the token has no art to
// draw, so a caller can lay a group out before drawing any of it.
float ButtonIconWidth(int style, const std::string& token, float height) {
    const ButtonIcon& icon = ButtonIconFor(style, token);
    return icon.id ? height * icon.aspect + 4.0f : 0.0f;
}
// One icon on its ink chip, left edge at x and vertically centred on y, in
// the caller's layout units through its own coordinate map. The Kenney art
// is white with see-through details (a D-pad direction's arm is red), so it
// needs the dark chip behind it to read at all and is never tinted past the
// fade's alpha: an ink tint would kill the red arm and the letter holes.
template <typename At>
bool DrawButtonIcon(ImDrawList* list, const At& at, float scale, int style, const std::string& token, float x,
                    float y, float height, int alpha = 255) {
    const ButtonIcon& icon = ButtonIconFor(style, token);
    if (!icon.id) return false;
    const float iconW = height * icon.aspect;
    list->AddRectFilled(at(x, y + height / 2), at(x + iconW + 4.0f, y - height / 2), IM_COL32(24, 18, 12, alpha),
                        5.0f * scale);
    list->AddImage(icon.id, at(x + 2.0f, y + height / 2), at(x + 2.0f + iconW, y - height / 2), ImVec2(0, 0),
                   ImVec2(1, 1), IM_COL32(255, 255, 255, alpha));
    return true;
}

// One gamepad slot's cell text in the Controls page's binding table: the
// slot's label, with "(also on <action>)" noted when another shown action
// answers to the same input: the button does both jobs in game, and the
// cell is where the player can see why. `shown` holds the page's actions in
// display order with their resolved names, so the note names the first
// conflicting action in that order. An empty slot never reaches here (the
// builder draws "-" for it).
// The note alone, so a cell drawn as a Kenney icon can keep the conflict
// beside the icon instead of dropping it with the label.
std::string GamepadSlotCellNote(int action, const std::string& name,
                                const std::vector<std::pair<int, std::vector<std::string>>>& shown) {
    for (const auto& [other, otherNames] : shown) {
        if (other == action) continue;
        if (std::find(otherNames.begin(), otherNames.end(), name) != otherNames.end())
            return std::string("(also on ") + kGamepadActionLabels[other] + ")";
    }
    return "";
}
std::string GamepadSlotCellText(int style, int action, const std::string& name,
                                const std::vector<std::pair<int, std::vector<std::string>>>& shown) {
    const std::string note = GamepadSlotCellNote(action, name, shown);
    return GamepadBindingLabel(name, style) + (note.empty() ? "" : " " + note);
}

// The [gamepad] grammar name for a captured input (a gamepad button index,
// or a PADEncodeAxisButton axis), through SDL's own name tables, with a
// direction suffix for the stick axes. Empty when the input is outside the
// bindable set: the stick clicks never bind (elsewhere in this file the
// right click cycles the Pixl and the left click switches character);
// CompleteRebind spends them as the capture's own gestures instead, the
// right click cancelling and the left click restoring the slot's default.
std::string GamepadCaptureName(uint32_t value) {
    if (PADIsAxisButton(value)) {
        const auto axis = static_cast<SDL_GamepadAxis>(PADAxisButtonAxis(value));
        const char* name = SDL_GetGamepadStringForAxis(axis);
        if (name == nullptr) return "";
        if (axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) return name;
        return std::string(name) + (PADAxisButtonNegative(value) ? "-" : "+");
    }
    if (value == SDL_GAMEPAD_BUTTON_LEFT_STICK || value == SDL_GAMEPAD_BUTTON_RIGHT_STICK) return "";
    const char* name = SDL_GetGamepadStringForButton(static_cast<SDL_GamepadButton>(value));
    return name != nullptr ? name : "";
}

void BeginRebind(RebindKind kind, uint16_t target, const char* label, bool secondary = false) {
    g_rebind = {};
    g_rebind.active = true;
    g_rebind.openPopup = true;
    g_rebind.kind = kind;
    g_rebind.port = static_cast<uint32_t>(g_controllerPort);
    g_rebind.target = target;
    g_rebind.secondary = secondary;
    g_rebind.label = label;
    g_rebind.deadline = Clock::now() + std::chrono::seconds(10);
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    std::copy_n(keys, std::min(count, static_cast<int>(g_rebind.keys.size())), g_rebind.keys.begin());
    g_rebind.mouse = SDL_GetMouseState(nullptr, nullptr);
    const int index = PADGetIndexForPort(g_rebind.port);
    if ((kind == RebindKind::Controller || kind == RebindKind::Gamepad) && index >= 0) {
        if (auto* pad = PADGetSDLGamepadForIndex(index)) {
            g_rebind.instance = SDL_GetGamepadID(pad);
            for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i)
                g_rebind.buttons[i] = SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(i));
            for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; ++i)
                g_rebind.axesReady[i] = std::abs(static_cast<int>(SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(i)))) < 8000;
        }
    }
}

void CompleteRebind(uint32_t value) {
    const auto& capture = g_rebind;
    if (capture.kind == RebindKind::Gamepad) {
        // The pad that was captured from sets the style table being edited.
        if (auto* pad = SDL_GetGamepadFromID(capture.instance)) {
            const int style = VirtualRemote::PadStyleOf(pad);
            const int action = capture.target / 4, slot = capture.target % 4;
            if (value == SDL_GAMEPAD_BUTTON_RIGHT_STICK) {
                // The right stick click cancels: the binding stays as it was.
            } else if (value == SDL_GAMEPAD_BUTTON_LEFT_STICK) {
                // The left stick click puts the slot's default back.
                RestoreGamepadSlotDefault(style, action, slot);
            } else if (const std::string name = GamepadCaptureName(value); !name.empty()) {
                BindGamepadSlot(style, action, slot, name);
            }
        }
        g_rebind.active = false;
        return;
    }
    if (capture.kind == RebindKind::Controller) {
        const int index = PADGetIndexForPort(capture.port);
        auto* pad = index >= 0 ? PADGetSDLGamepadForIndex(index) : nullptr;
        if (pad == nullptr || SDL_GetGamepadID(pad) != capture.instance) {
            g_rebind.active = false;
            return;
        }
        if (capture.secondary) PADSetAltButtonMapping(capture.port, {value, capture.target});
        else PADSetButtonMapping(capture.port, {value, capture.target});
        uint32_t count = 0, altCount = 0;
        auto* primary = PADGetButtonMappings(capture.port, &count);
        auto* alternate = PADGetAltButtonMappings(capture.port, &altCount);
        uint32_t primaryValue = PAD_NATIVE_BUTTON_INVALID, alternateValue = PAD_NATIVE_BUTTON_INVALID;
        for (uint32_t i = 0; i < count; ++i)
            if (primary[i].padButton == capture.target) primaryValue = primary[i].nativeButton;
        for (uint32_t i = 0; i < altCount; ++i)
            if (alternate[i].padButton == capture.target) alternateValue = alternate[i].nativeButton;
        std::string config = NativeBindingConfig(primaryValue);
        if (alternateValue != PAD_NATIVE_BUTTON_INVALID) config += ',' + NativeBindingConfig(alternateValue);
        for (size_t i = 0; i < kControllerButtons.size(); ++i)
            if (kControllerButtons[i].padButton == capture.target) RuntimeConfigFile::SetControllerButton(i, config);
    } else if (capture.kind == RebindKind::MuteHotkey) {
        g_muteHotkey = static_cast<int32_t>(value);
        RuntimeConfigFile::SetMuteHotkey(g_muteHotkey);
        g_rebind.active = false;
        return;
    } else if (capture.kind == RebindKind::KeyboardButton) {
        PADSetKeyButtonBinding(capture.port, {static_cast<int32_t>(value), capture.target});
    } else {
        PADSetKeyAxisBinding(capture.port, {static_cast<int32_t>(value), capture.target, 1});
    }
    PADSerializeMappings();
    g_rebind.active = false;
}

void DrawRebindPrompt() {
    if (g_rebind.openPopup) {
        ImGui::OpenPopup("Rebind input");
        g_rebind.openPopup = false;
    }
    if (!ImGui::BeginPopupModal("Rebind input", &g_rebind.active, ImGuiWindowFlags_AlwaysAutoResize)) {
        g_rebind.active = false;
        return;
    }
    if (g_rebind.active) {
        ImT::Text("Rebind: %s", g_rebind.label.c_str());
        ImT::TextUnformatted(g_rebind.kind == RebindKind::Controller
            ? "Press a controller button, pull a trigger, or move a stick."
            : g_rebind.kind == RebindKind::MuteHotkey
                ? "Press a keyboard key."
                : "Press a keyboard key or click a mouse button.");
        ImT::TextUnformatted("Release any held input first. Backspace or Delete clears the mapping.");
        ImT::TextUnformatted("Escape can be bound. F10 is reserved for settings.");
        const float remaining = std::chrono::duration<float>(g_rebind.deadline - Clock::now()).count();
        ImT::Text("Unmapped in %d seconds", std::max(0, static_cast<int>(std::ceil(remaining))));
        const bool clear = ImT::Button("Clear mapping");
        ImGui::SameLine();
        if (ImT::Button("Cancel")) g_rebind.active = false;
        // UI clicks must not become mouse bindings (buttons activate on release).
        const bool overControl = ImGui::IsAnyItemHovered();
        if (g_rebind.active && (clear || remaining <= 0.0f)) {
            CompleteRebind(g_rebind.kind == RebindKind::Controller ? PAD_NATIVE_BUTTON_DISABLED
                                                                  : static_cast<uint32_t>(PAD_KEY_INVALID));
        } else if (g_rebind.active && SDL_GetKeyboardFocus() != nullptr && g_rebind.kind != RebindKind::Controller) {
            int count = 0;
            const bool* keys = SDL_GetKeyboardState(&count);
            for (int i = 1; i < std::min(count, static_cast<int>(SDL_SCANCODE_COUNT)) && g_rebind.active; ++i) {
                if (keys[i] && !g_rebind.keys[i] && i != SDL_SCANCODE_F10) CompleteRebind(i);
                g_rebind.keys[i] = keys[i];
            }
            const uint32_t mouse = SDL_GetMouseState(nullptr, nullptr);
            for (int i = 1; i <= 5 && g_rebind.active; ++i)
                if (!overControl && g_rebind.kind != RebindKind::MuteHotkey &&
                    (mouse & ~g_rebind.mouse & (1u << (i - 1))) != 0) CompleteRebind(static_cast<uint32_t>(-i - 1));
            g_rebind.mouse = mouse;
        } else if (g_rebind.active && SDL_GetKeyboardFocus() != nullptr && g_rebind.kind == RebindKind::Controller) {
            auto* pad = SDL_GetGamepadFromID(g_rebind.instance);
            if (pad != nullptr) {
                for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT && g_rebind.active; ++i) {
                    const bool pressed = SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(i));
                    if (pressed && !g_rebind.buttons[i]) CompleteRebind(i);
                    g_rebind.buttons[i] = pressed;
                }
                for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT && g_rebind.active; ++i) {
                    const int value = SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(i));
                    if (std::abs(value) < 8000) g_rebind.axesReady[i] = true;
                    if (g_rebind.axesReady[i] && std::abs(value) >= 16384)
                        CompleteRebind(PADEncodeAxisButton(i, value < 0));
                }
            }
        }
    }
    if (!g_rebind.active) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void DrawKeyBinding(const char* label, int scancode, RebindKind kind, uint16_t target,
                    float width = 220.0f) {
    const std::string caption = std::string(KeyBindingName(scancode)) + "##binding";
    if (ImT::Button(caption.c_str(), ImVec2(width, 0.0f))) BeginRebind(kind, target, label);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    ImT::TextUnformatted(label);

}

bool DrawKeyboardSettings(uint32_t port) {
    uint32_t count = 0;
    auto* buttons = PADGetKeyButtonBindings(port, &count);
    bool enabled = buttons != nullptr;
    bool usePreset = false;
    if (ImT::Checkbox("Keyboard and mouse", &enabled)) {
        PADSetKeyboardActive(port, enabled);
        PADSerializeMappings();
        buttons = PADGetKeyButtonBindings(port, &count);
        usePreset = enabled && std::all_of(buttons, buttons + count, [](const auto& binding) {
            return binding.scancode == PAD_KEY_INVALID;
        });
    }
    if (!enabled) return false;
    ImT::TextDisabled("Replaces the gamepad on this port. F10 opens settings.");
    if (ImT::Button("Use WASD + mouse preset") || usePreset) {
        const std::array<int, PAD_BUTTON_COUNT> keys = {
            PAD_KEY_MOUSE_LEFT, SDL_SCANCODE_SPACE, SDL_SCANCODE_E, SDL_SCANCODE_Q,
            SDL_SCANCODE_RETURN, PAD_KEY_MOUSE_MIDDLE, SDL_SCANCODE_LSHIFT, PAD_KEY_MOUSE_RIGHT,
            SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
        };
        for (size_t i = 0; i < keys.size(); ++i)
            PADSetKeyButtonBinding(port, {keys[i], kControllerButtons[i].padButton});
        const std::array<int, PAD_AXIS_COUNT> axes = {
            SDL_SCANCODE_D, SDL_SCANCODE_A, SDL_SCANCODE_W, SDL_SCANCODE_S,
            SDL_SCANCODE_L, SDL_SCANCODE_J, SDL_SCANCODE_I, SDL_SCANCODE_K,
            SDL_SCANCODE_LSHIFT, PAD_KEY_MOUSE_RIGHT,
        };
        uint32_t axisCount = 0;
        auto* mappings = PADGetKeyAxisBindings(port, &axisCount);
        for (uint32_t i = 0; i < axisCount; ++i)
            PADSetKeyAxisBinding(port, {axes[i], mappings[i].padAxis, 1});
        PADSerializeMappings();
    }
    ImT::SeparatorText("Button mapping");
    for (uint32_t i = 0; i < count; ++i) {
        int key = buttons[i].scancode;
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(220.0f);
        DrawKeyBinding(PADGetButtonName(buttons[i].padButton), key, RebindKind::KeyboardButton, buttons[i].padButton);
        ImGui::PopID();
    }
    ImT::SeparatorText("Stick and trigger mapping");
    uint32_t axisCount = 0;
    auto* axes = PADGetKeyAxisBindings(port, &axisCount);
    for (uint32_t i = 0; i < axisCount; ++i) {
        int key = axes[i].scancode;
        ImGui::PushID(static_cast<int>(count + i));
        const char* direction = PADGetAxisDirectionLabel(axes[i].padAxis);
        const std::string label = std::string(PADGetAxisName(axes[i].padAxis)) + " " +
                                  (direction != nullptr ? direction : "");
        ImGui::SetNextItemWidth(220.0f);
        DrawKeyBinding(label.c_str(), key, RebindKind::KeyboardAxis, axes[i].padAxis);
        ImGui::PopID();
    }
    return true;
}

// Controller settings menu: port selection, controller assignment and button mapping.
int ExpressionResizeCallback(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

void DrawExpressionSettings() {
    ImT::SeparatorText("Expressions (Dolphin syntax)");
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 440.0f);
    ImT::TextDisabled(
        "Optional. An expression overrides nothing: its result is combined with the "
        "button mapping above. Operators ! & | ^ and functions if, min, max, clamp, "
        "timer, toggle, hold, tap, pulse, smooth, deadzone behave as they do in Dolphin.");
    ImGui::PopTextWrapPos();

    static std::array<std::string, InputBindings::kControls.size()> errors;
    static std::array<std::string, InputBindings::kControls.size()> buffers;
    static std::string importStatus;
    static int loadedPort = -1;
    static bool reloadBuffers = true;
    const auto port = static_cast<uint32_t>(g_controllerPort);

    if (loadedPort != g_controllerPort || reloadBuffers) {
        for (size_t i = 0; i < buffers.size(); ++i) {
            buffers[i] = InputBindings::GetExpression(port, i);
        }
        errors.fill(std::string());
        loadedPort = g_controllerPort;
        reloadBuffers = false;
    }

    if (ImT::Button("Import from Dolphin")) {
        const std::string path = InputBindings::DefaultDolphinConfigPath();
        std::string summary;
        std::string error;
        if (InputBindings::ImportDolphinConfig(path, g_controllerPort + 1, port, summary, error) < 0) {
            importStatus = error;
        } else {
            importStatus = summary;
            errors.fill(std::string());
            reloadBuffers = true;
        }
    }
    if (ImGui::IsItemHovered()) {
        ImT::SetTooltip("Reads [GCPad%d] from %%APPDATA%%\\Dolphin Emulator\\Config\\GCPadNew.ini,\n"
                          "or GCPadNew.ini next to the executable.", g_controllerPort + 1);
    }
    if (!importStatus.empty()) {
        ImT::TextDisabled("%s", importStatus.c_str());
    }

    for (size_t i = 0; i < InputBindings::kControls.size(); ++i) {
        ImGui::PushID(static_cast<int>(i) + 2000);
        std::string& text = buffers[i];
        ImGui::SetNextItemWidth(300.0f);
        if (ImT::InputText(InputBindings::kControls[i].label, text.data(), text.capacity() + 1,
                             ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize,
                             ExpressionResizeCallback, &text)) {
            std::string error;
            errors[i] = InputBindings::SetExpression(port, i, text, error) ? std::string() : error;
        }
        if (InputBindings::IsActive(port, i)) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "active");
        }
        if (!errors[i].empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.3f, 1.0f), "%s", errors[i].c_str());
        }
        ImGui::PopID();
    }
}

void DrawRumbleSettings() {
    ImT::SeparatorText("Vibration");
    if (ImT::Checkbox("Controller vibration", &g_rumbleEnabled)) {
        PAD_HLE_SetRumbleEnabled(g_rumbleEnabled);
        RuntimeConfigFile::SetRumbleEnabled(g_rumbleEnabled);
        if (!g_rumbleEnabled) {
            // Stop whatever is already running: the game will not send another
            // motor command until its own state machine decides to.
            constexpr std::array<uint32_t, PAD_MAX_CONTROLLERS> stopAll{
                PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD,
            };
            PADControlAllMotors(stopAll.data());
        }
    }
    if (ImGui::IsItemHovered()) {
        ImT::SetTooltip("Applies to every port.");
    }
}

void DrawControllerSettings() {
    ImT::TextUnformatted("Every connected gamepad controls Mario (player 1), mapped for its type.");
    // On the Switch build everything below is cut (decided Nov 1): port assignment, the mapping
    // wizard and editor, keyboard settings and Wii Remote pairing are PC-side machinery; the
    // console pairs pads itself and player 1 remaps through the Gamepad rows, so the page keeps
    // only what a Switch player can act on. Vibration goes too: see the Options page's row.
#if !defined(__SWITCH__)
    ImT::TextDisabled("Pick the controller type or remap buttons in the launcher's Controls page.");
    ImGui::Separator();
    for (int port = 0; port < PAD_MAX_CONTROLLERS; ++port) {
        const std::string label = "Port " + std::to_string(port + 1);
        ImT::RadioButton(label.c_str(), &g_controllerPort, port);
        if (port + 1 < PAD_MAX_CONTROLLERS) {
            ImGui::SameLine();
        }
    }

    ImGui::Separator();
    const uint32_t selectedGamePort = static_cast<uint32_t>(g_controllerPort);
    if (DrawKeyboardSettings(selectedGamePort)) {
        return;
    }
    ImGui::Separator();
    const char* currentName = PADGetName(selectedGamePort);
    ImT::Text("Assigned: %s", currentName != nullptr ? currentName : "None");
    if (ImT::MenuItem("Unassign controller")) {
        PADClearPort(selectedGamePort);
        g_configuredControllerIndices.fill(std::numeric_limits<int32_t>::min());
    }
    ImGui::Separator();
    controller_mapping_wizard::DrawSetupList();
    DrawWiiRemoteSettings(selectedGamePort);
    const uint32_t controllerCount = PADCount();
    if (controllerCount == 0) {
        ImT::TextDisabled("No controller connected");
        return;
    }

    if (ImT::BeginMenu("Assign connected controller")) {
        for (uint32_t index = 0; index < controllerCount; ++index) {
            const char* name = PADGetNameForControllerIndex(index);
            ImGui::PushID(static_cast<int>(index));
            if (ImT::MenuItem(name != nullptr ? name : "Unknown controller")) {
                PADSetPortForIndex(index, selectedGamePort);
                g_configuredControllerIndices.fill(std::numeric_limits<int32_t>::min());
                ApplyConfiguredMappings();
            }
            ImGui::PopID();
        }
        ImGui::EndMenu();
    }

    uint32_t mappingCount = 0;
    PADButtonMapping* mappings = PADGetButtonMappings(static_cast<uint32_t>(g_controllerPort), &mappingCount);
    if (mappings == nullptr || mappingCount != PAD_BUTTON_COUNT) {
        ImT::TextDisabled("Assign a controller to edit its buttons");
        return;
    }

    uint32_t altMappingCount = 0;
    PADButtonMapping* altMappings =
        PADGetAltButtonMappings(static_cast<uint32_t>(g_controllerPort), &altMappingCount);

    const auto writeBinding = [](size_t index, uint32_t primaryNative, uint32_t altNative) {
        std::string value = NativeBindingConfig(primaryNative);
        if (altNative != PAD_NATIVE_BUTTON_INVALID) {
            value += ',';
            value += NativeBindingConfig(altNative);
        }
        RuntimeConfigFile::SetControllerButton(index, value);
    };

    // Which rows show the second-binding combo without one being bound yet;
    // reset when the user switches ports so a stale "+" click doesn't linger.
    static std::array<bool, PAD_BUTTON_COUNT> altRowExpanded{};
    static int altRowExpandedPort = -1;
    if (altRowExpandedPort != g_controllerPort) {
        altRowExpandedPort = g_controllerPort;
        altRowExpanded.fill(false);
    }

    ImT::SeparatorText("Presets");
    if (ImT::Button("GameCube")) {
        const uint32_t port = static_cast<uint32_t>(g_controllerPort);
        PADRestoreDefaultMapping(port);
        uint32_t restoredCount = 0;
        if (PADButtonMapping* restored = PADGetButtonMappings(port, &restoredCount)) {
            for (size_t i = 0; i < kControllerButtons.size(); ++i) {
                const auto it = std::find_if(restored, restored + restoredCount, [&](const PADButtonMapping& mapping) {
                    return mapping.padButton == kControllerButtons[i].padButton;
                });
                if (it != restored + restoredCount) {
                    RuntimeConfigFile::SetControllerButton(i, NativeButtonForValue(it->nativeButton).configName);
                }
            }
        }
        altRowExpanded.fill(false);
        PADSerializeMappings();
        mappings = PADGetButtonMappings(port, &mappingCount);
    }
    const auto applyPreset = [&](const std::array<const char*, PAD_BUTTON_COUNT>& preset) {
        const uint32_t port = static_cast<uint32_t>(g_controllerPort);
        for (size_t i = 0; i < kControllerButtons.size(); ++i) {
            if (const NativeButtonItem* native = FindNativeButton(preset[i])) {
                PADSetButtonMapping(port, PADButtonMapping{native->nativeButton, kControllerButtons[i].padButton});
                PADSetAltButtonMapping(port,
                                       PADButtonMapping{PAD_NATIVE_BUTTON_INVALID, kControllerButtons[i].padButton});
                RuntimeConfigFile::SetControllerButton(i, preset[i]);
            }
        }
        altRowExpanded.fill(false);
        PADSerializeMappings();
        mappings = PADGetButtonMappings(port, &mappingCount);
    };

    ImGui::SameLine();
    if (ImT::Button("Classic Controller Pro")) {
        applyPreset(kClassicProPreset);
    }
    ImGui::SameLine();
    if (ImT::Button("PlayStation")) {
        applyPreset(kPlayStationPreset);
    }

    ImT::SeparatorText("Button mapping");
    ImT::TextDisabled("LT / L2 = left trigger. RT / R2 = right trigger.");
    ImT::TextDisabled("LB / L1 = left shoulder. RB / R1 = right shoulder.");
    ImT::TextDisabled("Click a binding, then press an input. No input for 10 seconds clears it.");
    const float bindingWidth = ImGui::CalcTextSize("Right shoulder (RB / R1)").x +
                               ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f;
    for (size_t i = 0; i < kControllerButtons.size(); ++i) {
        auto mappingIt = std::find_if(mappings, mappings + mappingCount, [&](const PADButtonMapping& mapping) {
            return mapping.padButton == kControllerButtons[i].padButton;
        });
        if (mappingIt == mappings + mappingCount) {
            continue;
        }
        PADButtonMapping* altIt = nullptr;
        if (altMappings != nullptr && altMappingCount == PAD_BUTTON_COUNT) {
            const auto it = std::find_if(altMappings, altMappings + altMappingCount, [&](const PADButtonMapping& mapping) {
                return mapping.padButton == kControllerButtons[i].padButton;
            });
            if (it != altMappings + altMappingCount) {
                altIt = it;
            }
        }

        const NativeButtonItem& current = NativeButtonForValue(mappingIt->nativeButton);
        ImGui::PushID(static_cast<int>(i));
        const auto drawThreshold = [&](PADButtonMapping* mapping, bool secondary) {
            if (!PADIsAxisButton(mapping->nativeButton)) return;
            int threshold = static_cast<int>(PADAxisButtonThreshold(mapping->nativeButton));
            ImGui::SetNextItemWidth(bindingWidth);
            if (ImT::SliderInt(secondary ? "##altThreshold" : "##primaryThreshold", &threshold,
                                 1, 100, "Threshold: %d%%", ImGuiSliderFlags_AlwaysClamp)) {
                const PADButtonMapping updated = {
                    PADAxisButtonIdentity(mapping->nativeButton) | (static_cast<uint32_t>(threshold) << 8),
                    mapping->padButton,
                };
                if (secondary) PADSetAltButtonMapping(selectedGamePort, updated);
                else PADSetButtonMapping(selectedGamePort, updated);
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                writeBinding(i, mappingIt->nativeButton,
                             altIt != nullptr ? altIt->nativeButton : PAD_NATIVE_BUTTON_INVALID);
                PADSerializeMappings();
            }
        };
        ImGui::BeginGroup();
        ImGui::SetNextItemWidth(bindingWidth);
        const std::string primaryCaption = std::string(current.label) + "##primary";
        if (ImT::Button(primaryCaption.c_str(), ImVec2(bindingWidth, 0.0f))) {
            BeginRebind(RebindKind::Controller, kControllerButtons[i].padButton, kControllerButtons[i].label);
        }
        drawThreshold(mappingIt, false);
        ImGui::EndGroup();
        if (altIt != nullptr) {
            const bool altBound = altIt->nativeButton != PAD_NATIVE_BUTTON_INVALID;
            if (!altBound && !altRowExpanded[i]) {
                ImGui::SameLine();
                if (ImT::SmallButton("+")) {
                    altRowExpanded[i] = true;
                    BeginRebind(RebindKind::Controller, kControllerButtons[i].padButton, kControllerButtons[i].label, true);
                }
                if (ImGui::IsItemHovered()) {
                    ImT::SetTooltip("Add a second binding; pressing either one works");
                }
            } else {
                ImGui::SameLine();
                ImT::TextUnformatted("or");
                ImGui::SameLine();
                ImGui::BeginGroup();
                const char* altLabel = altBound ? NativeButtonForValue(altIt->nativeButton).label : "None";
                ImGui::SetNextItemWidth(bindingWidth);
                const std::string altCaption = std::string(altLabel) + "##alt";
                if (ImT::Button(altCaption.c_str(), ImVec2(bindingWidth, 0.0f))) {
                    BeginRebind(RebindKind::Controller, kControllerButtons[i].padButton, kControllerButtons[i].label, true);
                }
                drawThreshold(altIt, true);
                ImGui::EndGroup();
            }
        }
        ImGui::SameLine();
        ImT::TextUnformatted(kControllerButtons[i].label);
        ImGui::PopID();
    }
    DrawExpressionSettings();
    DrawRumbleSettings();
#endif
}

void DrawAudioSettings() {
    ImGui::SetNextItemWidth(220.0f);
    if (ImT::SliderInt("Master", &g_audioVolumePercent, 0, 100, "%d%%")) {
        const float volume = static_cast<float>(g_audioVolumePercent) / 100.0f;
        AudioBackend::Instance().SetMasterVolume(volume);
        RuntimeConfigFile::SetAudioVolume(volume);
    }
    if (ImT::SliderInt("Music", &g_musicVolumePercent, 0, 100, "%d%%")) {
        const float volume = static_cast<float>(g_musicVolumePercent) / 100.0f;
        MusicAttenuation::SetMusicVolume(volume);
        RuntimeConfigFile::SetMusicVolume(volume);
    }
    if (ImT::SliderInt("Sound Effects", &g_soundEffectsVolumePercent, 0, 100, "%d%%")) {
        const float volume = static_cast<float>(g_soundEffectsVolumePercent) / 100.0f;
        MusicAttenuation::SetSoundEffectsVolume(volume);
        RuntimeConfigFile::SetSoundEffectsVolume(volume);
    }
    if (ImT::SliderInt("UI", &g_uiVolumePercent, 0, 100, "%d%%")) {
        const float volume = static_cast<float>(g_uiVolumePercent) / 100.0f;
        MusicAttenuation::SetUiVolume(volume);
        RuntimeConfigFile::SetUiVolume(volume);
    }
    if (ImT::SliderInt("Voices", &g_voicesVolumePercent, 0, 100, "%d%%")) {
        const float volume = static_cast<float>(g_voicesVolumePercent) / 100.0f;
        MusicAttenuation::SetVoicesVolume(volume);
        RuntimeConfigFile::SetVoicesVolume(volume);
    }
    const float labelColumn = ImGui::GetCursorPosX() + ImGui::CalcItemWidth();
    if (ImT::Checkbox("Mute", &g_audioMuted)) {
        AudioBackend::Instance().SetMuted(g_audioMuted);
        RuntimeConfigFile::SetAudioMuted(g_audioMuted);
    }
    ImGui::SameLine();
    DrawKeyBinding("Mute shortcut", g_muteHotkey, RebindKind::MuteHotkey, 0,
                   std::max(60.0f, labelColumn - ImGui::GetCursorPosX()));
    ImGui::Separator();
    if (ImT::Checkbox("Mix audio on a worker thread", &g_audioMixWorker)) {
        // Applies immediately: SetMixWorkerEnabled joins any in-flight mix
        // before switching, so the change never lands mid-frame.
        AxDspHle::SetMixWorkerEnabled(g_audioMixWorker);
        RuntimeConfigFile::SetAudioMixWorker(g_audioMixWorker);
    }
    if (ImGui::IsItemHovered()) {
        ImT::SetTooltip(
            "Runs the AX/DSP voice mix off the game thread. Turn this off if you "
            "suspect an audio problem; the mix then runs inline as it used to.");
    }
    ImGui::Separator();
    if (ImT::Checkbox("Mute game music while external media is playing",
                        &g_attenuateMusicWhenMediaPlays)) {
        MusicAttenuation::SetEnabled(g_attenuateMusicWhenMediaPlays);
        RuntimeConfigFile::SetAttenuateMusicWhenMediaPlays(g_attenuateMusicWhenMediaPlays);
    }
#if defined(__APPLE__)
    if (ImGui::IsItemHovered()) {
        ImT::SetTooltip(
            "Detects other apps with active audio output on macOS 14.2 or later. "
            "Apps that keep an output stream running silently may keep game music muted.");
    }
#endif
    if (g_attenuateMusicWhenMediaPlays) {
        if (MusicAttenuation::IsExternalMediaPlaying()) {
            ImT::TextDisabled("External media is playing; game music is muted.");
        } else if (!MusicAttenuation::IsMediaControlInitializationComplete()) {
            ImT::TextDisabled("Checking external audio...");
        } else if (!MusicAttenuation::IsMediaControlAvailable()) {
#if defined(__APPLE__)
            ImT::TextDisabled("External audio detection unavailable (requires macOS 14.2 or later).");
#else
            ImT::TextDisabled("Media controls are unavailable.");
#endif
        } else {
            ImT::TextDisabled("No external media is currently playing.");
        }
    }
}

// LAN Play: this PC's addresses for other players, and the devices asked for rooms directly
// (Tailscale doesn't carry broadcasts; netplay_lobby.h). Peers from `tailscale status` are asked
// anyway; this is for typing in a device's Tailscale name or address by hand.
void DrawLanPlaySettings() {
    static std::vector<std::string> ownAddresses;
    static uint64_t ownAddressesAt = 0;
    if (ownAddressesAt == 0 || SDL_GetTicks() - ownAddressesAt > 2000) {
        ownAddresses = NetplayLobby::OwnAddresses();
        ownAddressesAt = SDL_GetTicks();
    }
    ImT::TextUnformatted("Rooms are found on your Wi-Fi by themselves, and over Tailscale through");
    ImT::TextUnformatted("the devices in `tailscale status` and the ones below.");
    ImGui::Separator();
    ImT::TextUnformatted("This PC (tell other players one of these):");
    for (const auto& address : ownAddresses) {
        ImT::BulletText("%s%s", address.c_str(), address.rfind("100.", 0) == 0 ? "  (Tailscale)" : "");
    }
    ImGui::Separator();
    ImT::TextUnformatted("Devices asked for rooms directly:");
    const auto known = NetplayLobby::KnownDevices();
    if (known.empty()) {
        ImT::TextDisabled("none yet: playing together adds them");
    }
    for (const auto& device : known) {
        ImGui::PushID(device.c_str());
        if (ImT::SmallButton("Remove")) {
            NetplayLobby::RemoveKnownDevice(device);
        }
        ImGui::SameLine();
        ImT::TextUnformatted(device.c_str());
        ImGui::PopID();
    }
    static char entry[128] = {};
    static std::string result;
    ImGui::SetNextItemWidth(260.0f);
    const bool submitted = ImT::InputTextWithHint("##add-device", "Tailscale name or address", entry, sizeof(entry),
                                                    ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if ((ImT::Button("Add") || submitted) && entry[0] != '\0') {
        result = NetplayLobby::AddKnownDevice(entry) ? std::string("Added ") + entry : "Already in the list, or not a name";
        entry[0] = '\0';
    }
    if (!result.empty()) {
        ImT::TextDisabled("%s", result.c_str());
    }
}

void DrawGraphicsSettings() {
    g_displayMode = static_cast<int>(aurora_get_display_mode());
    // NSMBW: the aspect (original 4:3, 16:9, fill) lives in the Aspect menu (DisplaySettings).
    struct EffectFlag {
        const char* label;
        uint32_t flag;
    };
    static constexpr std::array<EffectFlag, 1> kEffectFlags = {{
        {"Disable bloom", 0x10u},
    }};

    for (const auto& effect : kEffectFlags) {
        bool disabled = (g_disabledPostProcessingPaths & effect.flag) != 0;
        if (ImT::Checkbox(effect.label, &disabled)) {
            if (disabled) {
                g_disabledPostProcessingPaths |= effect.flag;
            } else {
                g_disabledPostProcessingPaths &= ~effect.flag;
            }
            RuntimeGameGraphicsOptions::SetDisabledPostProcessingPaths(g_disabledPostProcessingPaths);
            RuntimeConfigFile::SetDisabledPostProcessingPaths(g_disabledPostProcessingPaths);
        }
    }
    ImT::TextDisabled("Applied when the next scene renderer is created.");
    ImGui::Separator();
    static constexpr const char* kDisplayModes[] = {
        "Windowed",
        "Borderless fullscreen",
        "Exclusive fullscreen",
    };
    if (ImT::Combo("Display mode", &g_displayMode, kDisplayModes, static_cast<int>(std::size(kDisplayModes)))) {
        const auto mode = static_cast<AuroraDisplayMode>(g_displayMode);
        aurora_set_display_mode(mode);
        const AuroraDisplayMode activeMode = aurora_get_display_mode();
        if (activeMode == mode) {
            RuntimeConfigFile::SetDisplayMode(std::string(kDisplayModeConfigNames[static_cast<size_t>(g_displayMode)]));
        } else {
            g_displayMode = static_cast<int>(activeMode);
        }
    }
    if (g_displayMode == AURORA_DISPLAY_MODE_EXCLUSIVE) {
        ImT::TextDisabled(
            "Requests the closest native-resolution display mode to the output frame "
            "rate (60 Hz, or the frame interpolation target).");
    }
    constexpr std::array<const char*, 2> kFrameInterpolationModes{
        "Off", "120 FPS",
    };
    const char* currentFrameInterpolationMode =
        kFrameInterpolationModes[static_cast<size_t>(g_frameInterpolationMode)];
    bool frameInterpolationModeChanged = false;
    if (ImT::BeginCombo("Frame interpolation (experimental)", currentFrameInterpolationMode)) {
        for (int mode = 0; mode < static_cast<int>(kFrameInterpolationModes.size()); ++mode) {
            const bool selected = g_frameInterpolationMode == mode;
            if (ImT::Selectable(kFrameInterpolationModes[static_cast<size_t>(mode)], selected)) {
                g_frameInterpolationMode = mode;
                frameInterpolationModeChanged = true;
            }
            if (selected) {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }
    if (frameInterpolationModeChanged) {
        const uint32_t targetFps = kFrameInterpolationTargetFps[static_cast<size_t>(g_frameInterpolationMode)];
        aurora_set_frame_interpolation_fps(targetFps);
        RuntimeConfigFile::SetFrameInterpolationFps(targetFps);
        LimitResolutionForFrameRate();
        if (aurora_get_display_mode() == AURORA_DISPLAY_MODE_EXCLUSIVE) {
            // Re-apply exclusive mode so the display refresh tracks the new target.
            aurora_set_display_mode(AURORA_DISPLAY_MODE_EXCLUSIVE);
        }
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 380.0f);
    ImT::TextDisabled("Frame interpolation is experimental, you might find visual artifacts");
    ImGui::PopTextWrapPos();
    if (bool vsync = g_vsync.load(); ImT::Checkbox("Vsync (no screen tearing)", &vsync)) {
        SetVSync(vsync);
        RuntimeConfigFile::SetVSync(vsync);
    }
#if defined(__APPLE__)
    const bool metalFxSupported = aurora_is_metalfx_spatial_supported();
    ImGui::BeginDisabled(!metalFxSupported);
    if (ImT::Checkbox("MetalFX spatial upscaling", &g_metalFxSpatialUpscaling)) {
        aurora_set_metalfx_spatial(g_metalFxSpatialUpscaling);
        RuntimeConfigFile::SetMetalFxSpatialUpscaling(g_metalFxSpatialUpscaling);
    }
    ImGui::EndDisabled();
    switch (aurora_get_metalfx_status()) {
    case AURORA_METALFX_ACTIVE:
        ImT::TextDisabled("Active: upscaling the game image before the overlay.");
        break;
    case AURORA_METALFX_NOT_UPSCALING:
        ImT::TextDisabled("Choose a lower internal resolution to use MetalFX.");
        break;
    case AURORA_METALFX_UNSUPPORTED:
        ImT::TextDisabled("Requires macOS 13+, Metal, and a MetalFX-capable GPU.");
        break;
    case AURORA_METALFX_ERROR:
        ImT::TextDisabled("Unavailable after a renderer error; toggle off and on to retry.");
        break;
    case AURORA_METALFX_DISABLED:
        if (metalFxSupported) {
            ImT::TextDisabled("Render below output resolution for sharper lower-cost output.");
        } else {
            ImT::TextDisabled("MetalFX spatial upscaling is unavailable on this device.");
        }
        break;
    }
#endif
    if (ImT::Checkbox("Disable copy filter", &g_disableCopyFilter)) {
        aurora_set_disable_copy_filter(g_disableCopyFilter);
        RuntimeConfigFile::SetDisableCopyFilter(g_disableCopyFilter);
    }
    if (ImT::Checkbox("Skip draws while shaders compile", &g_skipUnreadyPipelines)) {
        aurora_set_skip_unready_pipelines(g_skipUnreadyPipelines);
        RuntimeConfigFile::SetSkipUnreadyPipelines(g_skipUnreadyPipelines);
    }
    if (ImT::Checkbox("Show FPS", &g_showFps)) {
        RuntimeConfigFile::SetShowFps(g_showFps);
    }
    ImGui::Separator();
    ImT::Text("Graphics API: %s", GraphicsApiDisplayName());
}

// The last frames' times (the UI's frame is the presented one), for the graph.
constexpr int kFrameTimeCount = 180;
float g_frameTimes[kFrameTimeCount] = {};
int g_frameTimeNext = 0;

void DrawFrameGraph() {
    float last = g_frameTimes[(g_frameTimeNext + kFrameTimeCount - 1) % kFrameTimeCount];
    float peak = 0.0f, sum = 0.0f;
    int samples = 0;
    for (float t : g_frameTimes) {
        if (t <= 0.0f) continue;
        peak = std::max(peak, t);
        sum += t;
        ++samples;
    }
    ImT::Text("Frame: %.1f ms", last);
    ImT::TextDisabled("avg %.1f  max %.1f", samples > 0 ? sum / samples : 0.0f, peak);
    const float scale = ImGui::GetFontSize() / 13.0f;
    const ImVec2 size(kFrameTimeCount * scale, 50.0f * scale);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    ImDrawList* list = ImGui::GetWindowDrawList();
    // 0 to 33.3 ms (two 60 Hz frames), more when a frame took longer.
    const float top = std::max(100.0f / 3.0f, peak * 1.1f);
    const auto yOf = [&](float ms) { return origin.y + size.y - std::min(ms / top, 1.0f) * size.y; };
    list->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(0, 0, 0, 90));
    for (const float line : {1000.0f / 60.0f, 1000.0f / 30.0f}) {
        if (line < top) {
            list->AddLine(ImVec2(origin.x, yOf(line)), ImVec2(origin.x + size.x, yOf(line)), IM_COL32(255, 255, 255, 60));
        }
    }
    const float w = size.x / kFrameTimeCount;
    for (int i = 0; i < kFrameTimeCount; ++i) {
        const float t = g_frameTimes[(g_frameTimeNext + i) % kFrameTimeCount];
        if (t <= 0.0f) continue;
        const ImU32 color = t < 1000.0f / 55.0f ? IM_COL32(90, 220, 90, 230)
                            : t < 1000.0f / 28.0f ? IM_COL32(240, 200, 60, 230)
                                                  : IM_COL32(240, 80, 70, 240);
        const float x = origin.x + i * w;
        list->AddRectFilled(ImVec2(x, yOf(t)), ImVec2(x + std::max(w, 1.0f), origin.y + size.y), color);
    }
}

void DrawFpsOverlay() {
    AuroraPresentTiming presentTiming{};
    aurora_get_present_timing(&presentTiming);
    {
        const float dt = ImGui::GetIO().DeltaTime;
        g_frameTimes[g_frameTimeNext] = dt > 0.0f && dt < 1.0f ? dt * 1000.0f : 0.0f;
        g_frameTimeNext = (g_frameTimeNext + 1) % kFrameTimeCount;
    }
#if SPM_TOUCH_UI
    const bool textHere = false;  // DrawFpsNumber's: this plain box is too small to read on a phone
#else
    const bool textHere = g_showFps;
#endif
    if (!textHere && !g_frameGraph) {
        return;
    }

    const ImGuiIO& io = ImGui::GetIO();
    constexpr float kMargin = 10.0f;
#if SPM_TOUCH_UI
    const float top = g_showFps ? io.DisplaySize.y * 0.14f : kMargin;  // the graph hangs under the number
#else
    const float top = OverlayMenuVisible() ? ImGui::GetFrameHeight() + kMargin : kMargin;
#endif
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - kMargin, top), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_AlwaysAutoResize |
                                         ImGuiWindowFlags_NoDecoration |
                                         ImGuiWindowFlags_NoFocusOnAppearing |
                                         ImGuiWindowFlags_NoInputs |
                                         ImGuiWindowFlags_NoMove |
                                         ImGuiWindowFlags_NoNav |
                                         ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("FPS Overlay", nullptr, kFlags)) {
        if (!textHere) {
        } else if (presentTiming.sampleCount == 0) {
            ImT::TextUnformatted("FPS: --");
        } else {
            // Present timing includes the additional frames produced by
            // interpolation, so this remains the actual displayed FPS.
            ImT::Text("FPS: %.1f", presentTiming.framesPerSecond);
            // Replay-unsafe frames hold the presented cadence with duplicated
            // slots, so the counter alone reads 180 while the motion on screen
            // is 60 Hz. Surface the divergence instead of hiding it.
            if (presentTiming.effectiveFramesPerSecond <
                presentTiming.framesPerSecond * 0.95) {
                ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f), "Motion: %.1f",
                                   presentTiming.effectiveFramesPerSecond);
            }
        }
        if (g_frameGraph) {
            DrawFrameGraph();
        }
    }
    ImGui::End();
}

void DrawShaderCompilationStatus() {
    const uint32_t queuedPipelines = aurora_get_queued_pipeline_count();
    if (queuedPipelines == 0) {
        return;
    }

    constexpr float kMargin = 10.0f;
    const float top = OverlayMenuVisible() ? ImGui::GetFrameHeight() + kMargin : kMargin;
    ImGui::SetNextWindowPos(ImVec2(kMargin, top), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(7.0f, 4.0f));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoDecoration |
                                        ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoInputs |
                                        ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("Shader Compilation Status", nullptr, kFlags)) {
        ImGui::SetWindowFontScale(0.85f);
        ImT::Text("%u shader%s compiling", queuedPipelines, queuedPipelines == 1 ? "" : "s");
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void DrawStartupScreen() {
    if (!StartupScreenVisible()) {
        return;
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->Size, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(1.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 255));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration |
                                        ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoInputs |
                                        ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("Wiicompiled Startup", nullptr, kFlags)) {
        // The credits, in the game's own fonts when the game folder is readable (it always is once
        // the game can start), else in the overlay's font.
#if SPM_TOUCH_UI
        constexpr const char* kTitle = "Loading...";  // (no intro card: the setup screen has the credits)
#else
        constexpr const char* kTitle = "Made by JosiahG";
        constexpr const char* kCredit =
            "A Super Paper Mario PC recomp. Built on WiiCompiled's code.";
        // At the bottom of the screen.
        constexpr const char* kReport = "";
#endif
        // Super Paper Mario's own font, read from the game folder (font/papermarioset_US.bfn).
        static const std::shared_ptr<GameLayout::Font> pmFont = GameLayout::LoadFont("papermarioset_US.bfn");
        float startY = 0.0f;
        float titleHeight = ImGui::GetTextLineHeight();
        const bool gameFonts = GameLayout::FontReady(pmFont.get());
        char shaderLine[96] = {};
        if (g_bootShaderNotice && !g_bootShadersReady.load(std::memory_order_relaxed)) {
            std::snprintf(shaderLine, sizeof(shaderLine), "Compiling shaders... %u to go",
                          aurora_get_queued_pipeline_count());
        }
        if (gameFonts) {
            // A chapter-card style cover: storybook sky, paper hills, the heroes around a tilted
            // paper card, Tippi fluttering past. Sprites come from Play/startup/*.png.
            // On a phone only the sky and the hills, over the boot screens the game can't skip.
#if !SPM_TOUCH_UI
            struct Sprite { ImTextureID id{}; float w = 0, h = 0; };
            static std::unordered_map<std::string, Sprite> sprites;
            auto Spr = [&](const char* name) -> const Sprite& {
                auto it = sprites.find(name);
                if (it != sprites.end()) return it->second;
                Sprite sp;
                uint32_t w = 0, h = 0;
                const std::string file = name[0] == '@' ? std::string(name + 1) : std::string("startup/") + name + ".png";  // '@' = a path
                if (uint8_t* rgba = aurora_load_png_rgba(file.c_str(), &w, &h)) {
                    sp.id = aurora_imgui_add_texture(w, h, rgba);
                    sp.w = float(w);
                    sp.h = float(h);
                    std::free(rgba);
                }
                return sprites.emplace(name, sp).first->second;
            };
#endif
            ImDrawList* list = ImGui::GetWindowDrawList();
            const GameLayout::View view = GameLayout::GameView();
            const float t = static_cast<float>(ImGui::GetTime());
            const ImVec2 o = viewport->Pos, sz = viewport->Size;
            const float k = view.scale;
            auto S = [&](float x, float y) { return ImVec2(view.centerX + x * k, view.centerY - y * k); };
#if !SPM_TOUCH_UI
            // Sprite of height `hgt` layout units centred at (x, y), tilted by `ang`, optionally mirrored.
            auto Draw = [&](const char* name, float x, float y, float hgt, float ang, bool flip, uint32_t col = IM_COL32_WHITE) {
                const Sprite& sp = Spr(name);
                if (!sp.id || sp.h <= 0) return;
                const float hw = hgt * sp.w / sp.h * 0.5f, hh = hgt * 0.5f;
                const float c = std::cos(ang), sn = std::sin(ang);
                auto P = [&](float dx, float dy) { return S(x + dx * c - dy * sn, y + dx * sn + dy * c); };
                const float u0 = flip ? 1.f : 0.f, u1 = flip ? 0.f : 1.f;
                list->AddImageQuad(sp.id, P(-hw, hh), P(hw, hh), P(hw, -hh), P(-hw, -hh), ImVec2(u0, 0), ImVec2(u1, 0),
                                   ImVec2(u1, 1), ImVec2(u0, 1), col);
            };
            auto Shadow = [&](float x, float y, float w) {
                const ImVec2 c = S(x, y);
                ImVec2 pts[24];
                for (int j = 0; j < 24; ++j)
                    pts[j] = ImVec2(c.x + std::cos(j * 0.2618f) * w * k, c.y + std::sin(j * 0.2618f) * w * 0.18f * k);
                list->AddConvexPolyFilled(pts, 24, IM_COL32(20, 50, 20, 90));
            };
#endif
            // Sky, halftone dots, drifting paper clouds.
            list->AddRectFilledMultiColor(o, ImVec2(o.x + sz.x, o.y + sz.y), IM_COL32(64, 150, 230, 255),
                                          IM_COL32(64, 150, 230, 255), IM_COL32(170, 222, 255, 255),
                                          IM_COL32(170, 222, 255, 255));
            const float dot = std::max(6.0f, 14.0f * k);
            for (float y = o.y + sz.y * 0.3f; y < o.y + sz.y; y += dot * 1.6f)
                for (float x = o.x + std::fmod(y, dot * 1.6f); x < o.x + sz.x; x += dot * 1.6f)
                    list->AddCircleFilled(ImVec2(x, y), dot * 0.2f * (y - o.y) / sz.y, IM_COL32(255, 255, 255, 55), 8);
            for (int i = 0; i < 5; ++i) {
                const float span = sz.x + 400.0f * k;
                const float cx = o.x + std::fmod(i * span / 5.0f + t * (12.0f + i * 4.0f) * k, span) - 200.0f * k;
                const float cy = o.y + sz.y * (0.08f + 0.06f * (i % 3));
                const float r = (26.0f + 7.0f * (i % 2)) * k;
                for (int j = 0; j < 3; ++j)
                    list->AddCircleFilled(ImVec2(cx + (j - 1) * r * 1.1f + 3 * k, cy + (j == 1 ? -r * 0.35f : 0.f) + 3 * k), r, IM_COL32(40, 80, 140, 60), 24);
                for (int j = 0; j < 3; ++j)
                    list->AddCircleFilled(ImVec2(cx + (j - 1) * r * 1.1f, cy + (j == 1 ? -r * 0.35f : 0.f)), r, IM_COL32(255, 255, 255, 240), 24);
            }
            for (int i = 0; i < 9; ++i) {
                const float r = (110.0f + 40.0f * (i % 3)) * k;
                const ImVec2 c(o.x + sz.x * i / 8.0f, o.y + sz.y + r * 0.35f);
                list->AddCircleFilled(c, r + 4 * k, IM_COL32(20, 40, 20, 255), 48);
                list->AddCircleFilled(c, r, (i % 2) ? IM_COL32(86, 178, 74, 255) : IM_COL32(64, 150, 64, 255), 48);
            }
#if SPM_TOUCH_UI
            {
                // White with an ink edge, between the clouds and the hills.
                const auto say = GameLayout::Utf16(kTitle);
                for (int j = 0; j < 12; ++j) {
                    const float a = j * 0.5236f;
                    GameLayout::DrawText(list, view, *pmFont, say, std::cos(a) * 2.5f, std::sin(a) * 2.5f, 34.0f,
                                         0x18120CFFu, 0x18120CFFu, 1.0f, 1, 1);
                }
                GameLayout::DrawText(list, view, *pmFont, say, 0.0f, 0.0f, 34.0f, 0xFFFFFFFFu, 0xFFFFFFFFu, 1.0f, 1, 1);
                if (shaderLine[0] != '\0') {
                    const float bw = 180.0f, by = -44.0f;
                    list->AddRectFilled(S(-bw, by + 10), S(bw, by - 10), IM_COL32(24, 18, 12, 255), 5.0f * k);
                    list->AddRectFilled(S(-bw + 4, by + 6), S(bw - 4, by - 6), IM_COL32(250, 240, 210, 255), 3.0f * k);
                    const float sx = -bw + 4 + std::fmod(t * 0.6f, 1.0f) * (2 * bw - 58);
                    list->AddRectFilled(S(sx, by + 6), S(sx + 50, by - 6), IM_COL32(255, 196, 40, 255), 3.0f * k);
                    GameLayout::DrawText(list, view, *pmFont, GameLayout::Utf16(shaderLine), 0.0f, by - 26.0f, 15.0f,
                                         0x3A2A18FFu, 0x3A2A18FFu, 1.0f, 1, 1);
                }
            }
#else
            // The card.
            const float bob = std::sin(t * 1.6f) * 3.0f;
            const float ang = -0.025f + std::sin(t * 0.9f) * 0.006f;
            auto R = [&](float x, float y, float dx, float dy) {
                const float c = std::cos(ang), sn = std::sin(ang);
                return S(dx + x * c - y * sn, dy + bob + x * sn + y * c);
            };
            const float hw = 270.0f, hh = 140.0f, cardY = 20.0f;
            auto Q = [&](float dx, float dy, uint32_t col) {
                list->AddQuadFilled(R(-hw, cardY + hh, dx, dy), R(hw, cardY + hh, dx, dy), R(hw, cardY - hh, dx, dy), R(-hw, cardY - hh, dx, dy), col);
            };
            Q(12, -12, IM_COL32(0, 0, 0, 80));
            Q(0, 0, IM_COL32(255, 252, 240, 255));
            // Ruled lines, like a page from the Light Prognosticus.
            for (int i = 0; i < 6; ++i) {
                const float ly = cardY + hh - 50.0f - i * 40.0f;
                list->AddLine(R(-hw + 20, ly, 0, 0), R(hw - 20, ly, 0, 0), IM_COL32(170, 200, 230, 110), 2.0f * k);
            }
            list->AddQuad(R(-hw, cardY + hh, 0, 0), R(hw, cardY + hh, 0, 0), R(hw, cardY - hh, 0, 0), R(-hw, cardY - hh, 0, 0), IM_COL32(24, 18, 12, 255), 6.0f * k);
            list->AddTriangleFilled(R(hw - 40, cardY - hh, 0, 0), R(hw, cardY - hh + 40, 0, 0), R(hw - 40, cardY - hh + 40, 0, 0), IM_COL32(214, 206, 186, 255));
            list->AddTriangle(R(hw - 40, cardY - hh, 0, 0), R(hw, cardY - hh + 40, 0, 0), R(hw - 40, cardY - hh + 40, 0, 0), IM_COL32(24, 18, 12, 255), 3.0f * k);
            // Text, shrunk to fit inside the card.
            const float maxW = 2 * hw - 70.0f;
            auto Fit = [&](const std::u16string& u, float size) {
                const float w = GameLayout::MeasureText(*pmFont, u, size);
                return w > maxW ? size * maxW / w : size;
            };
            auto Outlined = [&](const char* text, float y, float size, uint32_t top, uint32_t bottom, float ink) {
                const auto u = GameLayout::Utf16(text);
                const float fs = Fit(u, size);
                for (int j = 0; j < 12; ++j) {
                    const float a = j * 0.5236f;
                    GameLayout::DrawText(list, view, *pmFont, u, std::cos(a) * ink, y + bob + std::sin(a) * ink, fs,
                                         0x18120CFFu, 0x18120CFFu, 1.0f, 1, 1);
                }
                GameLayout::DrawText(list, view, *pmFont, u, 0.0f, y + bob, fs, top, bottom, 1.0f, 1, 1);
            };
            Outlined("NEW SUPER PAPER BROS.", cardY + 88.0f, 40.0f, 0xFFF26BFFu, 0xFF9A1EFFu, 3.0f);
            Outlined("Made by JosiahG", cardY + 32.0f, 48.0f, 0xFF5A4AFFu, 0xC81E1EFFu, 3.0f);
            {
                const auto u = GameLayout::Utf16(kCredit);
                GameLayout::DrawText(list, view, *pmFont, u, 0.0f, cardY - 22.0f + bob, Fit(u, 17.0f), 0x3A2A18FFu,
                                     0x3A2A18FFu, 1.0f, 1, 1);
#if SPM_PORT_UI
                // The port's own credit, under the original and in its ink.
                const auto portCredit = GameLayout::Utf16(kPortCredit);
                GameLayout::DrawText(list, view, *pmFont, portCredit, 0.0f, cardY - 44.0f + bob,
                                     Fit(portCredit, 13.0f), 0x3A2A18FFu, 0x3A2A18FFu, 1.0f, 1, 1);
#endif
                // How to reach the settings, along the card's bottom edge.
#if defined(__SWITCH__)
                // No function keys on Switch: Options is the - hold the gamepad shim
                // turns into F10, and F11's fullscreen toggle has no Switch meaning, so it is
                // omitted rather than shown wrong.
                const auto hint = GameLayout::Utf16("Hold - = Options");
#else
                const auto hint = GameLayout::Utf16("HOME or F10 = Options   F11 = fullscreen / window");
#endif
                GameLayout::DrawText(list, view, *pmFont, hint, 0.0f, cardY - hh + 16.0f + bob, Fit(hint, 12.0f),
                                     0x6A5A48FFu, 0x6A5A48FFu, 1.0f, 1, 1);
            }
            if (shaderLine[0] != '\0') {
                const float bw = 180.0f, by = cardY - 70.0f;
                list->AddRectFilled(R(-bw, by + 10, 0, 0), R(bw, by - 10, 0, 0), IM_COL32(24, 18, 12, 255), 5.0f * k);
                list->AddRectFilled(R(-bw + 4, by + 6, 0, 0), R(bw - 4, by - 6, 0, 0), IM_COL32(250, 240, 210, 255), 3.0f * k);
                const float p = std::fmod(t * 0.6f, 1.0f);
                const float sx = -bw + 4 + p * (2 * bw - 58);
                list->AddRectFilled(R(sx, by + 6, 0, 0), R(sx + 50, by - 6, 0, 0), IM_COL32(255, 196, 40, 255), 3.0f * k);
                const auto u = GameLayout::Utf16(shaderLine);
                GameLayout::DrawText(list, view, *pmFont, u, 0.0f, by - 26.0f + bob, Fit(u, 15.0f), 0x3A2A18FFu, 0x3A2A18FFu,
                                     1.0f, 1, 1);
            } else {
                const float pop = 1.0f + 0.06f * std::sin(t * 5.0f), py = cardY - 80.0f + bob;
                // The start button of what the player is holding: the controller's own jump button (its icon), else
                // the keyboard's jump key. Both are 2 on the Wii Remote, which the cover waits for (frame_input.cpp).
#if defined(__SWITCH__)
                // The cover waits for the Wii Remote's A or 2 (frame_input.cpp), which a pad
                // sends through its Flip and Jump bindings. With the defaults that includes the
                // printed A (SDL's east token, the per-button set's b.png), which is kept as the
                // first choice so the shipped prompt never changes; after a remap that drops it,
                // the prompt names the first Jump or Flip input that has art, else the first one
                // in text, so it never asks for a button that no longer starts the game. Until
                // the pad's style is known, or if the file is not on the card, the button is
                // named in text instead, so the line never lays out a blank gap where the icon
                // would sit.
                // Before a pad has reported its style, assume the Switch's own buttons (the
                // only style a Switch pad reports), so the icon is there from the first frame
                // instead of the line starting as text and swapping to the icon later.
                const int reportedStyle = aurora_button_icon_style();
                const int padStyle = reportedStyle >= 0 ? reportedStyle : 2;
                static const char* const kStyleDirs[3] = {"xbox", "playstation", "nintendo"};
                std::string startToken;
                if (padStyle >= 0 && padStyle < 3) {
                    const controls_model::Bindings startBinds = BindingsFor(padStyle);
                    std::vector<std::string> starts = startBinds[controls_model::kJump];
                    for (const std::string& n : startBinds[controls_model::kFlip])
                        if (!controls_model::Has(starts, n)) starts.push_back(n);
                    if (controls_model::Has(starts, "b")) {
                        startToken = "b";
                    } else {
                        for (const std::string& n : starts)
                            if (!controls_model::ButtonIconFile(n).empty()) {
                                startToken = n;
                                break;
                            }
                        if (startToken.empty() && !starts.empty()) startToken = starts.front();
                    }
                }
                const std::string startFile = controls_model::ButtonIconFile(startToken);
                const auto aIconPath = padStyle >= 0 && padStyle < 3 && !startFile.empty()
                    ? RuntimeConfigFile::ApplicationDataDirectory() / "button_icons" /
                          kStyleDirs[padStyle] / "ui" / "buttons" / (startFile + ".png")
                    : std::filesystem::path();
                static std::filesystem::path aIconCheckedPath;
                static bool aIconPresent = false;
                if (aIconCheckedPath != aIconPath) {
                    aIconPresent = !aIconPath.empty() && std::filesystem::exists(aIconPath);
                    aIconCheckedPath = aIconPath;
                }
                const std::string icon = aIconPresent && !aIconPath.empty()
                    ? "@" + RuntimeConfigFile::PathToUtf8(aIconPath)
                    : std::string();
                const std::string startLabel = startToken.empty() ? std::string("A") : GamepadBindingLabel(startToken, padStyle);
                const auto press = GameLayout::Utf16(icon.empty() ? "Press " + startLabel + " to start!" : "Press");
#else
                const int padStyle = aurora_button_icon_style();
                static const char* const kStyleDirs[3] = {"xbox", "playstation", "nintendo"};
                const std::string icon = padStyle >= 0 && padStyle < 3
                    ? "@" + RuntimeConfigFile::PathToUtf8(RuntimeConfigFile::ApplicationDataDirectory() / "button_icons" /
                                                          kStyleDirs[padStyle] / "ui" / "jump.png")
                    : std::string();
                const auto press = GameLayout::Utf16(icon.empty() ? "Press " + Keybinds::KeyLabel(Keybinds::kJump) + " to start!" : "Press");
#endif
                const auto rest = GameLayout::Utf16("to start!");
                const float fs = Fit(icon.empty() ? press : GameLayout::Utf16("Press A or 2 to start!"), 26.0f) * pop;
                const float iconSize = 34.0f * pop, gap = 8.0f;
                const float wPress = GameLayout::MeasureText(*pmFont, press, fs);
                const float wRest = icon.empty() ? 0.0f : GameLayout::MeasureText(*pmFont, rest, fs);
                float x = -(wPress + (icon.empty() ? 0.0f : gap + iconSize + gap + wRest)) * 0.5f;
                const auto outlined = [&](const std::u16string& u, float at) {  // white outline, blue fill, like the title
                    for (int j = 0; j < 12; ++j) {
                        const float a = j * 0.5236f;
                        GameLayout::DrawText(list, view, *pmFont, u, at + std::cos(a) * 2.5f, py + std::sin(a) * 2.5f, fs,
                                             0xFFFFFFFFu, 0xFFFFFFFFu, 1.0f, 0, 1);
                    }
                    GameLayout::DrawText(list, view, *pmFont, u, at, py, fs, 0x3D8BFFFFu, 0x1A3FA0FFu, 1.0f, 0, 1);
                };
                if (g_strapInputAccepted.load(std::memory_order_relaxed)) {
                    // Start was pressed; the game is finishing its boot underneath. Say so,
                    // rather than keep asking for a press that has already been taken.
                    const auto starting = GameLayout::Utf16("Starting...");
                    outlined(starting, -GameLayout::MeasureText(*pmFont, starting, fs) * 0.5f);
                } else {
                    outlined(press, x);
                    if (!icon.empty()) {
                        x += wPress + gap;
                        // The icon is a white disc with the letter knocked out, drawn for a dark
                        // background: on the cream card it blends in, so an ink disc sits behind
                        // it, a touch wider, the same treatment as the Controls panel's icons.
                        list->AddCircleFilled(S(x + iconSize * 0.5f, py), iconSize * 0.54f * k, IM_COL32(24, 18, 12, 255));
                        Draw(icon.c_str(), x + iconSize * 0.5f, py, iconSize, 0.0f, false);
                        outlined(rest, x + iconSize + gap);
                    }
                }
            }
            // The heroes flank the card; Peach waves from the hills.
            Shadow(-345.0f, -118.0f, 62.0f);
            Draw("mario", -345.0f, -32.0f + std::abs(std::sin(t * 2.2f)) * 10.0f, 170.0f, -0.06f + std::sin(t * 2.2f) * 0.03f, false);
            Shadow(345.0f, -118.0f, 58.0f);
            Draw("luigi", 345.0f, -36.0f + std::abs(std::sin(t * 2.2f + 1.3f)) * 12.0f, 160.0f, 0.06f + std::sin(t * 2.2f + 1.3f) * 0.03f, false);
            Draw("peach", -150.0f, -175.0f + std::sin(t * 1.4f) * 4.0f, 110.0f, std::sin(t * 1.4f) * 0.04f, false);
            // Bowser stomps in from the bottom right, in front of the card.
            Shadow(200.0f, -232.0f, 70.0f);
            Draw("bowser", 200.0f, -160.0f + std::abs(std::sin(t * 1.3f)) * 6.0f, 150.0f, -0.04f + std::sin(t * 1.3f) * 0.03f, false);
            Draw("pixl", 40.0f, -185.0f + std::sin(t * 2.6f) * 8.0f, 60.0f, std::sin(t * 1.9f) * 0.15f, false);
            // Tippi loops around the card, trailing sparkles.
            const float tx = std::sin(t * 0.7f) * 330.0f, ty = 200.0f + std::sin(t * 1.4f) * 30.0f;
            for (int j = 1; j <= 5; ++j) {
                const float tt = t - j * 0.12f;
                Draw("sparkle", std::sin(tt * 0.7f) * 330.0f, 200.0f + std::sin(tt * 1.4f) * 30.0f, 34.0f - j * 4.0f, tt * 2.0f, false,
                     IM_COL32(255, 255, 255, 220 - j * 35));
            }
            Draw("tippi", tx, ty + std::sin(t * 9.0f) * 3.0f, 64.0f, std::cos(t * 0.7f) * 0.25f, std::cos(t * 0.7f) < 0.0f);
            // Twinkles scattered over the sky.
            const float tw[6][2] = {{-330, 165}, {-210, 230}, {250, 235}, {360, 150}, {-60, 245}, {110, 175}};
            for (int j = 0; j < 6; ++j) {
                const float s2 = 0.5f + 0.5f * std::sin(t * 2.4f + j * 1.7f);
                Draw("sparkle", tw[j][0], tw[j][1], 26.0f * s2 + 6.0f, t + j, false, IM_COL32(255, 255, 255, int(120 + 135 * s2)));
            }
#endif
            startY = view.centerY + 200.0f * k;
            titleHeight = 0.0f;
        } else {
            ImGui::SetWindowFontScale(1.25f);
            const ImVec2 titleSize = ImGui::CalcTextSize(kTitle);
            startY = std::max(0.0f, viewport->Size.y * 0.3f);
            ImGui::SetCursorPos(ImVec2(std::max(0.0f, (viewport->Size.x - titleSize.x) * 0.5f), startY));
            ImT::TextUnformatted(kTitle);
            ImGui::SetWindowFontScale(1.0f);
#if SPM_TOUCH_UI
            startY = ImGui::GetCursorPosY();
#else
            const float wrapWidth = std::min(viewport->Size.x - 48.0f, 640.0f);
            ImGui::SetCursorPos(ImVec2((viewport->Size.x - wrapWidth) * 0.5f, startY + titleSize.y * 2.0f));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrapWidth);
            ImT::TextUnformatted(kCredit);
            ImGui::PopTextWrapPos();
#if SPM_PORT_UI
            ImGui::SetCursorPosX((viewport->Size.x - wrapWidth) * 0.5f);
            ImGui::TextUnformatted(kPortCredit);
#endif
            startY = ImGui::GetCursorPosY();
            const ImVec2 reportSize = ImGui::CalcTextSize(kReport);
            ImGui::SetCursorPos(ImVec2(std::max(0.0f, (viewport->Size.x - reportSize.x) * 0.5f),
                                       viewport->Size.y - reportSize.y - 24.0f));
            ImT::TextUnformatted(kReport);
#endif
            titleHeight = 0.0f;
        }
        const ImVec2 titleSize{0.0f, titleHeight};
        if (!gameFonts && shaderLine[0] != '\0') {
            ImGui::SetWindowFontScale(0.9f);
            const float lineX = std::max(0.0f, (viewport->Size.x - ImGui::CalcTextSize(shaderLine).x) * 0.5f);
            ImGui::SetCursorPos(ImVec2(lineX, startY + titleSize.y * 1.8f));
            ImT::TextUnformatted(shaderLine);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void UpdateBootShaderState() {
    if (g_bootShadersReady.load(std::memory_order_relaxed)) {
        return;
    }
    const auto now = Clock::now();
    if (g_bootShaderWaitStart == Clock::time_point{}) {
        g_bootShaderWaitStart = now;
    }
    const uint32_t queued = aurora_get_queued_pipeline_count();
    g_bootShaderNotice |= queued > kBootShaderNoticeThreshold;
    if (queued == 0 || now - g_bootShaderWaitStart > kBootShaderWaitLimit) {
        g_bootShadersReady.store(true, std::memory_order_release);
    }
}

void DrawExitPrompt() {
    constexpr const char* kTitle = "Exit";
    if (g_exitPromptOpen && !ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    if (!ImGui::BeginPopupModal(kTitle, &g_exitPromptOpen, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImT::TextUnformatted("Quit the game?");
    if (ImT::Button("Exit", ImVec2(120.0f, 0.0f))) ExitForAuroraWindowClose();
    ImGui::SameLine();
    if (ImT::Button("Cancel", ImVec2(120.0f, 0.0f))) g_exitPromptOpen = false;
    if (!g_exitPromptOpen) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}


// Debug > Warp: every chapter room (spm_warp_rooms.inc, from the game's own map changes). The game switches room
// on its next frame (SpmMapSweep::RequestWarp); story progress and flags stay as they are.
struct WarpRoom { const char* map; const char* door; const char* group; const char* label; };
constexpr WarpRoom kWarpRooms[] = {
#include "spm_warp_rooms.inc"
};

bool ContainsNoCase(const char* hay, const char* needle) {
    std::string h = hay, n = needle;
    for (char& c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return h.find(n) != std::string::npos;
}

void DrawWarpMenu() {
    static char mapName[32] = "mac_02", doorName[32] = "";
    ImGui::SetNextItemWidth(160.0f);
    ImT::InputText(Tr("Map"), mapName, sizeof mapName);
    ImGui::SetNextItemWidth(160.0f);
    ImT::InputText(Tr("Door (optional)"), doorName, sizeof doorName);
    static bool usePos = false;
    static float arrival[3] = {};
    ImT::Checkbox(Tr("Arrive at X Y Z"), &usePos);
    ImGui::SameLine();
    ImGui::BeginDisabled(!usePos);
    ImGui::SetNextItemWidth(260.0f);
    ImGui::InputFloat3("##arrival", arrival, "%.0f");
    ImGui::EndDisabled();
    if (ImT::Button(Tr("Warp to this map"))) {
        SpmMapSweep::RequestWarp(mapName, doorName, usePos ? arrival : nullptr);
        SetTopBarVisible(false);
    }
    ImT::TextDisabled("%s", Tr("Warp: story progress and flags are not changed."));
    ImGui::Separator();

    static std::vector<const char*> groups;
    if (groups.empty()) {
        for (const auto& room : kWarpRooms)
            if (groups.empty() || std::strcmp(groups.back(), room.group) != 0) groups.push_back(room.group);
    }
    static int group = 0;
    static char roomFilter[48] = "";
    ImGui::SetNextItemWidth(260.0f);
    ImT::InputTextWithHint("##roomsearch", Tr("Search..."), roomFilter, sizeof roomFilter);
    const float leftWidth = 260.0f * std::max(1.0f, ImGui::GetIO().FontGlobalScale);
    if (ImGui::BeginChild("##warpgroups", ImVec2(leftWidth, 0.0f), true)) {
        for (int i = 0; i < static_cast<int>(groups.size()); ++i)
            if (ImT::Selectable(groups[i], group == i && !roomFilter[0])) { group = i; roomFilter[0] = 0; }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("##warprooms", ImVec2(0.0f, 0.0f), true)) {
        for (const auto& room : kWarpRooms) {
            const bool shown = roomFilter[0] ? (ContainsNoCase(room.label, roomFilter) || ContainsNoCase(room.map, roomFilter))
                                             : std::strcmp(room.group, groups[group]) == 0;
            if (!shown) continue;
            if (ImT::Selectable(room.label)) {
                SpmMapSweep::RequestWarp(room.map, room.door, usePos ? arrival : nullptr);
                SetTopBarVisible(false);
            }
        }
    }
    ImGui::EndChild();
}

struct DebugItemName { int id; const char* names[5]; };   // en, de, fr, es, it
constexpr DebugItemName kDebugItems[] = {
#include "spm_item_names.inc"
};


const char* DebugName(const DebugItemName& item) { return item.names[DebugLanguageIndex()]; }

void DrawItemsMenu() {
    static int itemId = 1;
    static char filter[48] = "";
    ImGui::SetNextItemWidth(220.0f);
    ImT::InputText(Tr("Filter"), filter, sizeof filter);
    if (ImGui::BeginChild("##debugitems", ImVec2(300.0f, 220.0f), true)) {
        std::string needle = filter;
        for (char& c : needle) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        for (const auto& item : kDebugItems) {
            char label[96];
            if (std::strcmp(item.names[0], DebugName(item)) != 0)
                std::snprintf(label, sizeof label, "%3d  %s  (%s)", item.id, DebugName(item), item.names[0]);
            else
                std::snprintf(label, sizeof label, "%3d  %s", item.id, DebugName(item));
            if (!needle.empty()) {
                std::string hay = label;
                for (const char* name : item.names) { hay += ' '; hay += name; }
                for (char& c : hay) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                if (hay.find(needle) == std::string::npos) continue;
            }
            if (ImT::Selectable(label, itemId == item.id)) itemId = item.id;
        }
    }
    ImGui::EndChild();
    ImGui::SetNextItemWidth(120.0f);
    ImT::InputInt(Tr("Item id"), &itemId);
    if (ImT::Button(Tr("Add to inventory"))) SpmMapSweep::AddItem(itemId);
    ImGui::SameLine();
    if (ImT::Button(Tr("Remove"))) SpmMapSweep::RemoveItem(itemId);
    ImT::TextDisabled(Tr("Add returns %d (1 = added, 0 = no room)"), SpmMapSweep::LastResult());
}

void DrawPartyMenu() {
    ImT::TextDisabled("%s", Tr("Adds the character / Pixl and makes it selectable."));
    for (const auto& item : kDebugItems) {
        if (item.id < 216 || item.id > 231) continue;
        char label[96];
        std::snprintf(label, sizeof label, "%s  (%d)", DebugName(item), item.id);
        if (ImT::MenuItem(label)) SpmMapSweep::Unlock(item.id, item.id >= 220);
    }
}

void DrawPlayerMenu() {
    static int coins = 100, hp = 100, maxHp = 100;
    ImGui::SetNextItemWidth(120.0f);
    ImT::InputInt(Tr("Coins"), &coins);
    ImGui::SameLine();
    if (ImT::Button(Tr("Add coins"))) SpmMapSweep::AddCoins(coins);
    ImGui::SetNextItemWidth(120.0f);
    ImT::InputInt(Tr("HP"), &hp);
    ImGui::SetNextItemWidth(120.0f);
    ImT::InputInt(Tr("Max HP"), &maxHp);
    if (ImT::Button(Tr("Set HP"))) SpmMapSweep::SetHp(hp, maxHp);
}

void DrawStoryMenu() {
    static int story = 19;
    ImT::Text(Tr("Story position (GSW 0): %d"), SpmMapSweep::Gsw0());
    ImGui::SetNextItemWidth(160.0f);
    ImT::InputInt("##story", &story);
    ImGui::SameLine();
    ImGui::PushID("story");   // several "Set"/"Read" buttons share this page: give each its own ID
    if (ImT::Button(Tr("Set"))) SpmMapSweep::SetGsw(0, story);
    ImGui::PopID();
    if (ImT::Button("-1")) SpmMapSweep::SetGsw(0, SpmMapSweep::Gsw0() - 1);
    ImGui::SameLine();
    if (ImT::Button("+1")) SpmMapSweep::SetGsw(0, SpmMapSweep::Gsw0() + 1);
    ImGui::Separator();
    static int index = 1, value = 0;
    ImGui::SetNextItemWidth(120.0f);
    ImT::InputInt(Tr("GSW index"), &index);
    ImGui::SetNextItemWidth(120.0f);
    ImT::InputInt(Tr("Value (0-255)"), &value);
    if (ImT::Button(Tr("Set GSW"))) SpmMapSweep::SetGsw(index, value);
}

void DrawFlagsMenu() {
    static int flag = 0;
    ImGui::SetNextItemWidth(140.0f);
    ImT::InputInt(Tr("Flag (GSWF)"), &flag);
    ImGui::PushID("flag");
    if (ImT::Button(Tr("Set"))) SpmMapSweep::SetSystemFlag(flag, true);
    ImGui::PopID();
    ImGui::SameLine();
    if (ImT::Button(Tr("Clear"))) SpmMapSweep::SetSystemFlag(flag, false);
    ImGui::SameLine();
    ImGui::PushID("flag");
    if (ImT::Button(Tr("Read"))) SpmMapSweep::ReadSystemFlag(flag);
    ImGui::PopID();
    ImT::TextDisabled(Tr("Last read: %d"), SpmMapSweep::LastResult());
}

bool g_hudMap = false, g_hudPos = false, g_hudInputs = false;

const char* DebugItemLabel(int id) {
    for (const auto& item : kDebugItems) if (item.id == id) return DebugName(item);
    return "?";
}

void DrawDebugHud() {
    if (!g_hudMap && !g_hudPos && !g_hudInputs) return;
    SpmMapSweep::RequestState();
    SpmMapSweep::DebugState st;
    if (!SpmMapSweep::GetState(st)) return;
    ImGui::SetNextWindowPos(ImVec2(10.0f, g_topBarVisible ? ImGui::GetFrameHeight() + 10.0f : 10.0f));
    ImGui::SetNextWindowBgAlpha(0.45f);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration |
                                        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoInputs |
                                        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("Debug HUD", nullptr, kFlags)) {
        if (g_hudMap) ImT::Text(Tr("Map %s"), st.map);
        if (g_hudPos) ImT::Text("X %.2f  Y %.2f  Z %.2f", st.pos[0], st.pos[1], st.pos[2]);
        if (g_hudInputs) {
            static const struct { uint16_t bit; const char* name; } kButtons[] = {
                {0x0800, "A"}, {0x0400, "B"}, {0x0200, "1"}, {0x0100, "2"}, {0x1000, "-"}, {0x0010, "+"},
                {0x0008, "Up"}, {0x0004, "Down"}, {0x0001, "Left"}, {0x0002, "Right"}};
            std::string line = "Inputs:";
            for (const auto& b : kButtons) if (st.held & b.bit) line += std::string(" ") + b.name;
            ImT::TextUnformatted(line.c_str());
        }
    }
    ImGui::End();
}

void DrawHudMenu() {
    ImT::Checkbox(Tr("Map name"), &g_hudMap);
    ImT::Checkbox(Tr("Position (X Y Z)"), &g_hudPos);
    ImT::Checkbox(Tr("Controller inputs"), &g_hudInputs);
}

// The pouch snapshot holds the guest's big-endian bytes.
int PouchS32(const SpmMapSweep::DebugState& st, int offset) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(st.pouch) + offset;
    return int(int32_t(uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]));
}
int PouchS16(const SpmMapSweep::DebugState& st, int offset) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(st.pouch) + offset;
    return int(int16_t(uint16_t(p[0]) << 8 | p[1]));
}

void DrawStatsMenu() {
    static const struct { const char* name; int offset; } kStats[] = {
        {"Level", 0x04}, {"Attack", 0x08}, {"HP", 0x0C}, {"Max HP", 0x10}, {"XP", 0x18}, {"Coins", 0x1C}, {"Arcade tokens", 0x688}};
    static int values[7] = {};
    SpmMapSweep::RequestState();
    SpmMapSweep::DebugState st;
    const bool have = SpmMapSweep::GetState(st);
    if (ImT::Button(Tr("Read current values")) && have)
        for (int i = 0; i < 7; ++i) values[i] = PouchS32(st, kStats[i].offset);
    for (int i = 0; i < 7; ++i) {
        ImGui::PushID(i);
        int now = 0;
        if (have) now = PouchS32(st, kStats[i].offset);
        ImGui::SetNextItemWidth(120.0f);
        ImT::InputInt(Tr(kStats[i].name), &values[i], 1, 10);
        ImGui::SameLine();
        if (ImT::Button(Tr("Set"))) SpmMapSweep::SetPouch(kStats[i].offset, values[i]);
        ImGui::SameLine();
        ImT::TextDisabled(Tr("now %d"), now);
        ImGui::PopID();
    }
}

void DrawInventoryMenu() {
    SpmMapSweep::RequestState();
    SpmMapSweep::DebugState st;
    if (!SpmMapSweep::GetState(st)) { ImT::TextDisabled("%s", Tr("Not in a map.")); return; }
    auto s16 = [&](int offset) { return PouchS16(st, offset); };
    ImT::TextDisabled("%s", Tr("Click an entry to remove it. Add items from the Items menu."));
    if (ImGui::CollapsingHeader(Tr("Key items"), ImGuiTreeNodeFlags_DefaultOpen)) {
        for (int i = 0; i < 32; ++i) {
            const int id = s16(0x20 + 2 * i);
            if (!id) continue;
            char label[96]; std::snprintf(label, sizeof label, "%d  %s##k%d", id, DebugItemLabel(id), i);
            if (ImT::MenuItem(label)) SpmMapSweep::RemoveItem(id);
        }
    }
    if (ImGui::CollapsingHeader(Tr("Usable items"), ImGuiTreeNodeFlags_DefaultOpen)) {
        for (int i = 0; i < 10; ++i) {
            const int id = s16(0x60 + 2 * i);
            if (!id) continue;
            char label[96]; std::snprintf(label, sizeof label, "%d  %s##u%d", id, DebugItemLabel(id), i);
            if (ImT::MenuItem(label)) SpmMapSweep::RemoveItem(id);
        }
    }
    if (ImGui::CollapsingHeader(Tr("Characters and Pixls"), ImGuiTreeNodeFlags_DefaultOpen)) {
        ImT::TextDisabled("%s", Tr("The character you play can't be removed."));
        bool tippi = st.tippi;
        if (ImT::Checkbox(DebugItemLabel(220), &tippi)) SpmMapSweep::SetTippi(tippi);
        if (ImT::Button(Tr("Remove all Pixls"))) {   // Tippi stays; the Pixl in use goes last
            int inUse = 0;
            for (int i = 0; i < 16; ++i) {
                const int id = PouchS16(st, 0xC4 + 4 * i + 2);
                if (id == 0 || id == 220) continue;
                if (id == st.curPixl) inUse = id;
                else SpmMapSweep::RemoveCharOrPixl(id);
            }
            if (inUse) SpmMapSweep::RemoveCharOrPixl(inUse);
        }
        for (int i = 0; i < 20; ++i) {
            const int offset = 0xB4 + 4 * i;
            const int id = s16(offset + 2);
            if (!id) continue;
            char label[96];
            const bool inUse = id == st.curChar || id == st.curPixl;
            std::snprintf(label, sizeof label, "%d  %s%s%s##c%d", id, DebugItemLabel(id), st.pouch[offset] ? Tr("  [selectable]") : "",
                          inUse ? Tr("  [in use]") : "", i);
            if (ImT::MenuItem(label) && id != st.curChar) SpmMapSweep::RemoveCharOrPixl(id);
        }
    }
}

void DrawVariablesMenu() {
    static int type = 0, index = 0, value = 0;
    ImGui::SetNextItemWidth(140.0f);
    ImT::Combo(Tr("Type"), &type, "GSW\0GSWF\0LSW\0LSWF\0");
    ImGui::SetNextItemWidth(140.0f);
    ImT::InputInt(Tr("Number"), &index);
    ImGui::SetNextItemWidth(140.0f);
    ImT::InputInt(Tr("Value"), &value);
    ImGui::PushID("var");
    if (ImT::Button(Tr("Read"))) SpmMapSweep::ReadVar(type, index);
    ImGui::PopID();
    ImGui::SameLine();
    ImGui::PushID("var");
    if (ImT::Button(Tr("Set"))) SpmMapSweep::SetVar(type, index, value);
    ImGui::PopID();
    ImT::TextDisabled(Tr("Last read: %d"), SpmMapSweep::LastResult());
}

const char* PitRoom(bool flopside, int floor) {
    static char room[16];
    int n;
    if (floor == 100) n = flopside ? 70 : 30;
    else if (floor % 10 == 0) n = (flopside ? 60 : 20) + (floor <= 20 ? 1 : floor <= 40 ? 2 : floor <= 60 ? 3 : 4);
    else n = (flopside ? 40 : 0) + (floor <= 25 ? 1 : floor <= 49 ? 2 : floor <= 75 ? 3 : 4);
    std::snprintf(room, sizeof room, "dan_%02d", n);
    return room;
}

void DrawPitMenu() {
    static int pit = 0, floor = 1;
    ImGui::SetNextItemWidth(140.0f);
    ImT::Combo(Tr("Pit"), &pit, "Flipside\0Flopside\0");
    ImGui::SetNextItemWidth(140.0f);
    ImT::InputInt(Tr("Floor"), &floor);
    floor = std::clamp(floor, 1, 100);
    ImT::TextDisabled(Tr("Room %s (experimental)"), PitRoom(pit == 1, floor));
    if (ImT::Button(Tr("Warp"))) {
        SpmMapSweep::SetGsw(1, (floor - 1) + (pit == 1 ? 100 : 0));
        SpmMapSweep::RequestWarp(PitRoom(pit == 1, floor), nullptr);
        SetTopBarVisible(false);
    }
}

void DrawDebugMenu() {
    ImGui::SetNextItemWidth(150.0f);
    ImT::Combo("Language / Langue", &g_debugLanguage_ui, "Auto (game)\0English\0Deutsch\0Fran\xc3\xa7" "ais\0Espa\xc3\xb1ol\0Italiano\0");
    g_debugLanguage = g_debugLanguage_ui - 1;
    ImGui::Separator();
    if (ImT::BeginMenu(Tr("Warp / TP"))) { DrawWarpMenu(); ImGui::EndMenu(); }
    if (ImT::BeginMenu(Tr("Story / Variables"))) { DrawStoryMenu(); ImGui::EndMenu(); }
    if (ImT::BeginMenu(Tr("Items"))) { DrawItemsMenu(); ImGui::EndMenu(); }
    if (ImT::BeginMenu(Tr("Inventory"))) { DrawInventoryMenu(); ImGui::EndMenu(); }
    if (ImT::BeginMenu(Tr("Pit of 100 Trials"))) { DrawPitMenu(); ImGui::EndMenu(); }
    if (ImT::BeginMenu(Tr("Script variables"))) { DrawVariablesMenu(); ImGui::EndMenu(); }
    if (ImT::BeginMenu(Tr("HUD displays"))) { DrawHudMenu(); ImGui::EndMenu(); }
    if (ImT::BeginMenu(Tr("Stats"))) { DrawStatsMenu(); ImGui::EndMenu(); }
    if (ImT::BeginMenu(Tr("Characters / Pixls"))) { DrawPartyMenu(); ImGui::EndMenu(); }
    if (ImT::BeginMenu(Tr("Player"))) { DrawPlayerMenu(); ImGui::EndMenu(); }
    if (ImT::BeginMenu(Tr("Flags"))) { DrawFlagsMenu(); ImGui::EndMenu(); }
}


// ------------------------------------------------------------------------------------------------------------
// F10 window: tabs along the top, pages on the left, the page's content on the right.
float g_menuScale = 1.5f;
bool g_menuScaleLoaded = false;

void LoadMenuScale() {
    g_menuScaleLoaded = true;
    std::ifstream in("menu_scale.txt");
    float v = 0.0f;
    int lang = 0;
    if (in >> v && v >= 0.8f && v <= 2.5f) g_menuScale = v;
    if (in >> lang && lang >= 0 && lang <= 5) { g_debugLanguage_ui = lang; g_debugLanguage = lang - 1; }
}

void SaveMenuScale() {
    std::ofstream out("menu_scale.txt", std::ios::trunc);
    out << g_menuScale << "\n" << g_debugLanguage_ui << "\n";
}

void DrawGeneralPage() {
    ImGui::SetNextItemWidth(240.0f);
    if (ImGui::Combo(Tr("Menu language"), &g_debugLanguage_ui, "Auto (game)\0English\0Deutsch\0Fran\xc3\xa7" "ais\0Espa\xc3\xb1ol\0Italiano\0")) {
        g_debugLanguage = g_debugLanguage_ui - 1;
        SaveMenuScale();
    }
    ImGui::SetNextItemWidth(240.0f);
    ImT::SliderFloat(Tr("Menu size"), &g_menuScale, 0.8f, 2.5f, "%.2fx");
    if (ImGui::IsItemDeactivatedAfterEdit()) SaveMenuScale();
    ImGui::Separator();
    const auto resolutionIt = std::find_if(kResolutions.begin(), kResolutions.end(), [](const ResolutionItem& item) {
        return std::fabs(item.scale - g_resolutionScale) < 0.001f;
    });
    ImGui::SetNextItemWidth(240.0f);
    if (ImT::BeginCombo(Tr("Resolution"), resolutionIt != kResolutions.end() ? resolutionIt->label : "Custom")) {
        for (const auto& resolution : kResolutions) {
            const bool selected = std::fabs(resolution.scale - g_resolutionScale) < 0.001f;
            ImGui::BeginDisabled(IsHighFrameRateMode() && IsHighResolutionScale(resolution.scale));
            if (ImT::Selectable(resolution.label, selected)) SetResolutionScale(resolution.scale);
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
    uint32_t pictureWidth = 0, pictureHeight = 0;
    AuroraGetPictureSize(&pictureWidth, &pictureHeight);
    ImT::TextDisabled("%ux%u", pictureWidth, pictureHeight);
    const DisplaySettings::Settings display = DisplaySettings::Current();
    const auto aspectIt = std::find_if(kAspects.begin(), kAspects.end(), [&](const AspectItem& item) {
        return item.mode == display.aspect;
    });
    ImGui::SetNextItemWidth(240.0f);
    if (ImT::BeginCombo(Tr("Aspect"), aspectIt != kAspects.end() ? aspectIt->label : "Custom")) {
        for (const auto& aspect : kAspects)
            if (ImT::Selectable(aspect.label, aspect.mode == display.aspect)) SetAspectMode(aspect.mode);
        ImGui::EndCombo();
    }
    if ((display.aspect != DisplaySettings::kAspect4x3) != DisplaySettings::GameWidescreen())
        ImT::TextDisabled("Switching between 4:3 and widescreen takes effect after a restart.");
}

void DrawAudioPage() { DrawAudioSettings(); DrawRebindPrompt(); }
void DrawGraphicsPage() { DrawGraphicsSettings(); }
void DrawControlsPage() {
#if !defined(__SWITCH__)
    bool mouse = RuntimeConfigFile::MousePointer(true);
    if (ImT::Checkbox(Tr("Mouse acts as the Wii pointer"), &mouse)) RuntimeConfigFile::SetMousePointer(mouse);
    ImT::TextDisabled("%s", Tr("Moving the mouse over the game aims Tippi's pointer, and a click presses A."));
    ImGui::Separator();
#endif
    DrawControllerSettings();
    DrawRebindPrompt();
}
void DrawLanPage() { DrawLanPlaySettings(); }

void DrawGameplayPage() {
    bool coins = SpinningCoins();
    if (ImT::Checkbox(Tr("Spinning coins and animated tiles"), &coins)) SetSpinningCoins(coins);
}


void DrawWatchPage() {
    bool on = SpmMapSweep::WatchEnabled();
    if (ImT::Checkbox(Tr("Watch flags"), &on)) SpmMapSweep::SetWatch(on);
    ImGui::SameLine();
    if (ImT::Button(Tr("Clear log"))) SpmMapSweep::ClearWatchLog();
    ImT::TextDisabled("%s", Tr("Changes appear here: pick up an item or open a chest to see which flag it sets."));
    ImGui::Separator();
    if (ImGui::BeginChild("##watchlog", ImVec2(0.0f, 0.0f), true)) {
        const auto log = SpmMapSweep::GetWatchLog();
        for (size_t i = log.size(); i > 0; --i) ImT::TextUnformatted(log[i - 1].c_str());
    }
    ImGui::EndChild();
}

void DrawQuickPage() {
    if (ImT::Button(Tr("Heal"))) SpmMapSweep::Heal();
    ImGui::SameLine();
    if (ImT::Button(Tr("Set 99 coins"))) SpmMapSweep::SetPouch(0x1C, 99);
    if (ImT::Button(Tr("Unlock all characters and Pixls")))
        for (int id = 217; id <= 231; ++id) SpmMapSweep::Unlock(id, id >= 220);
    if (ImT::Button(Tr("Save position"))) SpmMapSweep::SavePosition();
    ImGui::SameLine();
    ImGui::BeginDisabled(!SpmMapSweep::HasSavedPosition());
    if (ImT::Button(Tr("Load position"))) SpmMapSweep::LoadPosition();
    ImGui::EndDisabled();
    {
        SpmMapSweep::RequestState();
        SpmMapSweep::DebugState st;
        if (SpmMapSweep::GetState(st)) ImT::TextDisabled(Tr("Position: %.0f  %.0f  %.0f"), st.pos[0], st.pos[1], st.pos[2]);
        static float target[3] = {};
        ImGui::SetNextItemWidth(260.0f);
        ImGui::InputFloat3("##teleport", target, "%.0f");
        ImGui::SameLine();
        if (ImT::Button(Tr("Teleport"))) SpmMapSweep::TeleportTo(target[0], target[1], target[2]);
        ImT::TextUnformatted(Tr("Gravity:"));
        static const char* const kGravity[] = {"Down", "Up (upside down)", "Left", "Right"};
        for (int dir = 0; dir < 4; ++dir) {
            ImGui::SameLine();
            if (ImT::Button(Tr(kGravity[dir]))) SpmMapSweep::SetGravity(dir);
        }
    }
    ImGui::Separator();
    DrawPlayerMenu();
    ImGui::Separator();
    DrawStatsMenu();
}

void DrawDisplayPage() {
    static int gameLang = -1;
    if (gameLang < 0) {
        switch (RuntimeConfigFile::Language()) {
        case 2: gameLang = 1; break;
        case 3: gameLang = 2; break;
        case 4: gameLang = 3; break;
        case 5: gameLang = 4; break;
        default: gameLang = 0; break;
        }
    }
    static constexpr const char* kCodes[] = {"en", "de", "fr", "es", "it"};
    ImGui::SetNextItemWidth(150.0f);
    if (ImGui::Combo(Tr("Game language"), &gameLang, "English\0Deutsch\0Fran\xc3\xa7" "ais\0Espa\xc3\xb1ol\0Italiano\0"))
        RuntimeConfigFile::SetLanguage(kCodes[gameLang]);
    ImGui::TextDisabled("%s", Tr("Takes effect after restarting the game."));
    ImGui::Separator();
    DrawHudMenu();
}


void DrawFlagListPage() {
    SpmMapSweep::RequestFlagSnapshot();
    DrawFlagsMenu();
}

void DrawStoryPage() { DrawStoryMenu(); ImGui::Separator(); DrawVariablesMenu(); }

enum MenuTab { kTabSettings, kTabEnhancements, kTabNetwork, kTabDev, kTabCount };
constexpr const char* kTabNames[kTabCount] = {"Settings", "Enhancements", "Network", "Dev Tools"};
struct MenuPage { int tab; const char* name; void (*draw)(); };
const MenuPage kPages[] = {
    {kTabSettings, "General", DrawGeneralPage},
    {kTabSettings, "Audio", DrawAudioPage},
    {kTabSettings, "Graphics", DrawGraphicsPage},
    {kTabSettings, "Controls", DrawControlsPage},
    {kTabEnhancements, "Gameplay", DrawGameplayPage},
    {kTabNetwork, "LAN Play", DrawLanPage},
    {kTabDev, "Warp", DrawWarpMenu},
    {kTabDev, "Player", DrawQuickPage},
    {kTabDev, "Items", DrawItemsMenu},
    {kTabDev, "Inventory", DrawInventoryMenu},
    {kTabDev, "Characters / Pixls", DrawPartyMenu},
    {kTabDev, "Story / Variables", DrawStoryPage},
    {kTabDev, "Flags", DrawFlagListPage},
    {kTabDev, "Flag watch", DrawWatchPage},
    {kTabDev, "Pit of 100 Trials", DrawPitMenu},
    {kTabDev, "Display / Language", DrawDisplayPage},
};
constexpr int kPageCount = int(sizeof kPages / sizeof kPages[0]);


void DrawMainWindow() {
    if (!g_menuScaleLoaded) LoadMenuScale();
    if (!g_topBarVisible) { ImGui::GetIO().FontGlobalScale = 1.0f; return; }
    ImGui::GetIO().FontGlobalScale = g_menuScale;
    static int tab = kTabSettings;
    static int page = 0;
    static char search[48] = "";

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::GetBackgroundDrawList()->AddRectFilled(viewport->Pos,
        ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y), IM_COL32(0, 0, 0, 140));
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x * 0.5f, viewport->Pos.y + viewport->Size.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(viewport->Size.x * 0.88f, viewport->Size.y * 0.88f), ImGuiCond_Always);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoSavedSettings;
    if (!ImGui::Begin("##nspbmenu", nullptr, kFlags)) { ImGui::End(); return; }

    for (int t = 0; t < kTabCount; ++t) {
        if (t) ImGui::SameLine();
        if (ImT::Selectable(Tr(kTabNames[t]), tab == t && !search[0], 0,
                              ImVec2(ImGui::CalcTextSize(Tr(kTabNames[t])).x + 24.0f, 0.0f))) {
            tab = t;
            search[0] = 0;
            for (int i = 0; i < kPageCount; ++i) if (kPages[i].tab == t) { page = i; break; }
        }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220.0f);
    ImT::InputTextWithHint("##search", Tr("Search..."), search, sizeof search);
    const float titleWidth = ImGui::CalcTextSize(Tr("Title screen")).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    const float closeWidth = ImGui::CalcTextSize(Tr("Close (F10)")).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    const float exitWidth = ImGui::CalcTextSize(Tr("Exit")).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SameLine(ImGui::GetWindowWidth() - titleWidth - closeWidth - exitWidth - ImGui::GetStyle().ItemSpacing.x * 3.0f - 8.0f);
    if (ImT::Button(Tr("Title screen"))) {   // back to the title screen (from a map), menu closed
        SpmMapSweep::ReturnToTitle();
        SetTopBarVisible(false);
    }
    ImGui::SameLine();
    if (ImT::Button(Tr("Close (F10)"))) SetTopBarVisible(false);
    ImGui::SameLine();
    if (ImT::Button(Tr("Exit"))) g_exitPromptOpen = true;
    ImGui::Separator();

    if (ImGui::BeginChild("##pages", ImVec2(210.0f, 0.0f), true)) {
        for (int i = 0; i < kPageCount; ++i) {
            const bool shown = search[0] ? ContainsNoCase(Tr(kPages[i].name), search) || ContainsNoCase(kPages[i].name, search)
                                         : kPages[i].tab == tab;
            if (!shown) continue;
            if (ImT::Selectable(Tr(kPages[i].name), page == i)) { page = i; tab = kPages[i].tab; }
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("##content", ImVec2(0.0f, 0.0f), true)) kPages[page].draw();
    ImGui::EndChild();
    ImGui::End();
}

void DrawTopBar() {
#if SPM_PORT_UI
    // Switch has no top bar: upstream's Options menu is the port's menu,
    // and the Developer shell that used to draw in this slot was retired
    // into that menu's Developer and Diagnostics pages. Nothing draws here.
    return;
#endif
    static bool s_wasVisible = false;
    const bool justOpened = g_topBarVisible && !s_wasVisible;
    s_wasVisible = g_topBarVisible;
    if (!g_topBarVisible) {
        return;
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::GetBackgroundDrawList()->AddRectFilled(viewport->Pos,
        ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y),
        IM_COL32(0, 0, 0, 70));
    constexpr float kHintMargin = 10.0f;
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x * 0.5f,
                                 viewport->Pos.y + ImGui::GetFrameHeight() + kHintMargin),
                            ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    if (ImGui::Begin("Settings input hint", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoFocusOnAppearing)) {
        for (const char* line : {"Settings open - game controls disabled.",
                                 "Press F10 to return to the game."}) {
            ImGui::SetCursorPosX((ImGui::GetWindowWidth() - ImGui::CalcTextSize(line).x) * 0.5f);
            ImT::TextUnformatted(line);
        }
    }
    ImGui::End();
    if (!ImGui::BeginMainMenuBar()) return;
    if (justOpened) {
        // Navigation only reads keys for the focused window, and nothing on
        // the console ever focuses this one (there is no mouse to click it),
        // so claim focus on the frame the bar appears. The gamepad shim's
        // synthetic Alt tap then moves navigation into the menu layer.
        ImGui::SetWindowFocus();
    }

    ImT::TextUnformatted("New Super Paper Bros.");
    ImGui::Separator();
    const auto resolutionIt = std::find_if(kResolutions.begin(), kResolutions.end(), [](const ResolutionItem& item) {
        return std::fabs(item.scale - g_resolutionScale) < 0.001f;
    });
    const char* resolutionLabel = resolutionIt != kResolutions.end() ? resolutionIt->label : "Custom";
    const std::string resolutionMenuLabel = std::string("Resolution: ") + resolutionLabel;
    if (ImT::BeginMenu(resolutionMenuLabel.c_str())) {
        for (const auto& resolution : kResolutions) {
            const bool selected = std::fabs(resolution.scale - g_resolutionScale) < 0.001f;
            const bool disabled = IsHighFrameRateMode() && IsHighResolutionScale(resolution.scale);
            ImGui::BeginDisabled(disabled);
            const bool clicked = ImT::MenuItem(resolution.label, nullptr, selected);
            ImGui::EndDisabled();
            if (clicked) {
                SetResolutionScale(resolution.scale);
            }
        }
        uint32_t pictureWidth = 0;
        uint32_t pictureHeight = 0;
        AuroraGetPictureSize(&pictureWidth, &pictureHeight);
        ImGui::Separator();
        ImT::TextDisabled("Rendering %ux%u", pictureWidth, pictureHeight);
        ImGui::EndMenu();
    }

    const DisplaySettings::Settings display = DisplaySettings::Current();
    const auto aspectIt = std::find_if(kAspects.begin(), kAspects.end(), [&](const AspectItem& item) {
        return item.mode == display.aspect;
    });
    const std::string aspectMenuLabel =
        std::string("Aspect: ") + (aspectIt != kAspects.end() ? aspectIt->label : "Custom");
    if (ImT::BeginMenu(aspectMenuLabel.c_str())) {
        for (const auto& aspect : kAspects) {
            if (ImT::MenuItem(aspect.label, nullptr, aspect.mode == display.aspect)) {
                SetAspectMode(aspect.mode);
            }
        }
        // The game reads 4:3 versus widescreen once, at boot.
        if ((display.aspect != DisplaySettings::kAspect4x3) != DisplaySettings::GameWidescreen()) {
            ImGui::Separator();
            ImT::TextDisabled("Switching between 4:3 and widescreen takes effect after a restart.");
        }
        ImGui::EndMenu();
    }

    if (ImT::BeginMenu("Graphics")) {
        DrawGraphicsSettings();
        ImGui::EndMenu();
    }

    if (ImT::BeginMenu("Controller settings")) {
        DrawControllerSettings();
        // Nest capture under this menu so opening/closing the modal preserves
        // the settings popup and its current port and scroll position.
        DrawRebindPrompt();
        ImGui::EndMenu();
    }

    if (ImT::BeginMenu("LAN Play")) {
        DrawLanPlaySettings();
        ImGui::EndMenu();
    }

    if (ImT::BeginMenu("Debug")) {
        DrawDebugMenu();
        ImGui::EndMenu();
    }

    const std::string audioLabel = g_audioMuted
        ? "Audio: Muted"
        : "Audio: " + std::to_string(g_audioVolumePercent) + "%";
    // Keep the popup ID stable while the Master slider changes the visible
    // label. Without the ### suffix, ImGui treats every new percentage as a
    // different menu and closes the popup on the first drag update.
    const std::string audioMenuLabel = audioLabel + "###AudioSettingsMenu";
    if (ImT::BeginMenu(audioMenuLabel.c_str())) {
        DrawAudioSettings();
        DrawRebindPrompt();
        ImGui::EndMenu();
    }

    const ImGuiStyle& style = ImGui::GetStyle();
    const float hideWidth = ImGui::CalcTextSize("Hide (F10)").x + style.FramePadding.x * 2.0f;
    const float exitWidth = ImGui::CalcTextSize("X").x + style.FramePadding.x * 2.0f;
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),
                                  ImGui::GetWindowWidth() - hideWidth - exitWidth - style.ItemSpacing.x - 8.0f));
    if (ImT::MenuItem("Hide (F10)")) {
        SetTopBarVisible(false);
    }
    if (ImT::MenuItem("X")) {
        g_exitPromptOpen = true;
    }
    ImGui::EndMainMenuBar();
}

bool IsToggleKey(const SDL_Event& event, SDL_Scancode code) {
    return event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.scancode == code;
}

bool IsMouseActivity(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
        return true;
    default:
        return false;
    }
}

// Runs on the thread that pumps SDL events (the same one that calls Draw), so
// the SDL cursor calls are safe here.
void UpdateCursorAutoHide() {
    const bool shouldHide =
        !OverlayMenuVisible() && Clock::now() - g_lastMouseActivity >= kCursorAutoHideDelay;
    if (shouldHide == g_cursorHidden) {
        return;
    }
    g_cursorHidden = shouldHide;
    // ImGui_ImplSDL3_NewFrame calls SDL_ShowCursor every frame unless this flag is set.
    if (shouldHide) {
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        SDL_HideCursor();
    } else {
        ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        SDL_ShowCursor();
    }
}

// Alt+Enter toggles the display mode inside aurora without going through the
// F10 combo, so the active mode is compared against the last persisted one
// every frame and written back on change.
void PersistDisplayModeIfChanged() {
    const int active = static_cast<int>(aurora_get_display_mode());
    if (active == g_displayMode) {
        return;
    }
    g_displayMode = active;
    RuntimeConfigFile::SetDisplayMode(std::string(kDisplayModeConfigNames[static_cast<size_t>(active)]));
}

// ---- The L3/R3 radial ----------------------------------------------------------
// The stick clicks' other mode (Options > Game > Stick clicks; Cycle stays the
// default until this is hardware-proven). A click asks the game thread for a
// guarded snapshot (SpmMapSweep::RequestRadialSnapshot: in a map, no pause
// menu, Mario in the player's control, the world not already frozen), and only
// a snapshot that comes back opens the ring: a refused press shows nothing and
// logs its reason. While the ring is up the world is frozen the Options way
// (SetGamePaused, guest system level 2), guest input is blocked and every held
// button stays suppressed until let go, and Options cannot open over it, so the
// one saved freeze level is never shared. The same stick aims, but only after
// it has recentred once, so clicking while moving preselects nothing; the
// D-pad steps, A chooses, B, the same click, eight idle seconds, leaving the
// map or losing the pad backs out. Confirming unfreezes FIRST and only then
// queues the exact change, which revalidates in live gameplay: the change
// never runs while the world is frozen, and the job queue is FIFO, so the
// unfreeze job is ahead of it even in the same frame. Closing arms the input
// guard before anything else (spm_radial.h): the first hardware run leaked
// the confirming A and the cancelling B into the game, because the SDL press
// closes the menu before the game thread samples the button held, and
// Tippi's pointer walked in over the frozen world, because the guest input
// block never blanks the emulated IR pointer. The menu closes first, its
// buttons stay suppressed until let go, and the pointer is the ring's while
// it is up. Paper cards in the port's menu style, carrying the game's own
// icon for each item and its font, both read at run time from the player's
// disc (GameLayout::LoadGameIcon / LoadFont): no shipped art, and a disc
// without the icon set keeps the names alone. The logging-only instrument
// in spm_map_sweep.cpp stays, for the pause menu's own TPL.
void ApplyInputBlockState();
std::atomic<bool> g_radialOpen{false};  // read by the input filter on the game thread
bool g_radialPending = false, g_radialPendingPixl = false;
SDL_JoystickID g_radialPad = 0;
Clock::time_point g_radialPendingSince{}, g_radialOpenedAt{};
SpmMapSweep::RadialSnapshot g_radial;
SpmRadial::Selector g_radialSel;
#if SPM_TOUCH_UI
std::atomic<bool> g_radialCancelRequest{false};  // the phone's Back while the ring is up
#endif
std::atomic<bool> g_radialClosePending{false};  // a close the input filter has not captured yet
SpmRadial::InputGuard g_radialGuard;             // game thread only (FilterMenuInput)

#if SPM_TOUCH_UI
Clock::time_point g_nothingToSwapUntil{};  // the touch button found nothing to pick from: say so (DrawNothingToSwap)
#endif
int64_t RadialNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}
const char* RadialWhat(bool pixl) { return pixl ? "pixl" : "character"; }
std::string RadialEntryName(const SpmMapSweep::RadialEntry& entry, bool pixl) {
    for (const DebugItemName& item : kDebugItems)
        if (item.id == entry.itemId) return DebugName(item);
    char fallback[32];
    std::snprintf(fallback, sizeof fallback, "%s %d", pixl ? "Pixl" : "Character", entry.itemId);
    return fallback;
}
void EndRadial() {
    // The order is the fix: arm the capture first, then close the menu, then
    // unfreeze, so a game sample racing any step of it either still sees the
    // menu open or captures whatever the closing press is holding. No game
    // input resumes ahead of the guard.
    g_radialClosePending = true;
    g_radialOpen = false;
    g_radialSel.Cancel();
    SpmMapSweep::SetGamePaused(false);
    SpmMapSweep::LogRadialSystemLevel("closed");
    ApplyInputBlockState();
}
void CancelRadial(const char* why) {
    if (!g_radialOpen) return;
    RT_LOGF(RT_TAG_RUNTIME, "[radial] %s cancelled: %s (highlighted %d, current %d)\n", RadialWhat(g_radial.pixl), why,
            g_radial.entries[g_radialSel.highlighted].value, g_radial.current);
    EndRadial();
}
void ConfirmRadial() {
    if (!g_radialOpen) return;
    const SpmMapSweep::RadialSnapshot snapshot = g_radial;
    const int index = g_radialSel.Confirm();
    if (index < 0 || index >= snapshot.count) {
        EndRadial();
        return;
    }
    const int value = snapshot.entries[index].value;
    RT_LOGF(RT_TAG_RUNTIME, "[radial] %s confirmed: %d (current %d), unfreezing before the change\n",
            RadialWhat(snapshot.pixl), value, snapshot.current);
    EndRadial();  // the unfreeze job goes in first, always
    if (value == snapshot.current) {
        RT_LOGF(RT_TAG_RUNTIME, "[radial] %s %d already in use, no change queued\n", RadialWhat(snapshot.pixl), value);
    } else if (snapshot.pixl) {
        SpmMapSweep::SelectPixl(value);
    } else {
        SpmMapSweep::SelectCharacter(value);
    }
}
void BeginRadial(bool pixl, SDL_JoystickID pad) {
    if (g_radialOpen || g_radialPending) return;
    if (SpmPrepareGraphics::GetStatus().running) {
        RT_LOGF(RT_TAG_RUNTIME, "[radial] %s refused: Prepare graphics is running\n", RadialWhat(pixl));
        return;
    }
    if (!SpmMapSweep::RequestRadialSnapshot(pixl, pad == 0)) return;  // (pad 0: the touch buttons)
    g_radialPending = true;
    g_radialPendingPixl = pixl;
    g_radialPad = pad;
    g_radialPendingSince = Clock::now();
}
void UpdateRadial() {
    if (g_radialPending) {
        if (g_optOpen) {  // Options won the frame: the ring never stacks on it
            SpmMapSweep::CancelRadialSnapshot();
            g_radialPending = false;
            RT_LOGF(RT_TAG_RUNTIME, "[radial] %s cancelled: Options opened first\n", RadialWhat(g_radialPendingPixl));
            return;
        }
        SpmMapSweep::RadialSnapshot snapshot;
        const int taken = SpmMapSweep::TakeRadialSnapshot(snapshot);
        if (taken == 0) {
            if (Clock::now() - g_radialPendingSince >= std::chrono::milliseconds(2500)) {
                SpmMapSweep::CancelRadialSnapshot();
                g_radialPending = false;
                RT_LOGF(RT_TAG_RUNTIME, "[radial] %s cancelled: the snapshot never came back\n",
                        RadialWhat(g_radialPendingPixl));
            }
            return;
        }
        g_radialPending = false;
#if SPM_TOUCH_UI
        if (taken == -2 && g_radialPad == 0) g_nothingToSwapUntil = Clock::now() + std::chrono::milliseconds(2200);
#endif
        if (taken < 0) return;  // refused on the game thread, with its log line there
        g_radial = snapshot;
        int current = 0;
        for (int i = 0; i < g_radial.count; ++i)
            if (g_radial.entries[i].value == g_radial.current) current = i;
        g_radialSel.Open(g_radial.count, current, RadialNowMs());
        g_radialOpen = true;
        g_radialOpenedAt = Clock::now();
        // Host input stops now; the guest freeze is the same queued level-2
        // job Options rides, and the readback queued behind it proves in
        // the log that it engaged.
        ApplyInputBlockState();
        SpmMapSweep::SetGamePaused(true);
        SpmMapSweep::LogRadialSystemLevel("open");
        RT_LOGF(RT_TAG_RUNTIME, "[radial] %s open: %d selectable, current %d, highlighted %d\n",
                RadialWhat(g_radial.pixl), g_radial.count, g_radial.current,
                g_radial.entries[g_radialSel.highlighted].value);
        return;
    }
    if (!g_radialOpen) return;
    if (SpmMapSweep::Seq() != 2) {
        CancelRadial("left the map");
        return;
    }
#if SPM_TOUCH_UI
    if (g_radialCancelRequest.exchange(false)) {
        CancelRadial("Back");
        return;
    }
#endif
    if (g_radialSel.TimedOut(RadialNowMs())) {
        CancelRadial("timeout");
        return;
    }
    SDL_Gamepad* pad = SDL_GetGamepadFromID(g_radialPad);
    if (pad == nullptr) pad = SDL_OpenGamepad(g_radialPad);
    if (pad == nullptr) return;  // a real disconnect arrives as its own event
    const auto axis = [&](SDL_GamepadAxis which) {
        return std::clamp(float(SDL_GetGamepadAxis(pad, which)) / 32767.0f, -1.0f, 1.0f);
    };
    if (g_radial.pixl) {
        g_radialSel.Aim(axis(SDL_GAMEPAD_AXIS_RIGHTX), axis(SDL_GAMEPAD_AXIS_RIGHTY), RadialNowMs());
    } else {
        g_radialSel.Aim(axis(SDL_GAMEPAD_AXIS_LEFTX), axis(SDL_GAMEPAD_AXIS_LEFTY), RadialNowMs());
    }
}
// A gamepad button while a radial stands. True when the radial owns the press,
// which while it is open is every press: Guide and the other click included.
// A and B are the printed buttons: on the Switch shim A is EAST and B SOUTH;
// elsewhere SDL's positional A/B are SOUTH and EAST.
// Radial confirm/back stay the fixed Nintendo convention (A chooses, B
// backs out, said in the ring, the row help and the README): following the
// bound actions here would re-route a flown guard stack for a prompt that
// is already truthful, so it is deliberately not done in this rebuild.
bool RadialButton(int button, SDL_JoystickID which) {
#if defined(__SWITCH__)
    constexpr int kConfirm = SDL_GAMEPAD_BUTTON_EAST, kBack = SDL_GAMEPAD_BUTTON_SOUTH;
#else
    constexpr int kConfirm = SDL_GAMEPAD_BUTTON_SOUTH, kBack = SDL_GAMEPAD_BUTTON_EAST;
#endif
    const int click = (g_radialPending ? g_radialPendingPixl : g_radial.pixl) ? SDL_GAMEPAD_BUTTON_RIGHT_STICK
                                                                              : SDL_GAMEPAD_BUTTON_LEFT_STICK;
    if (g_radialPending) {
        if (which == g_radialPad && button == click) {
            SpmMapSweep::CancelRadialSnapshot();
            g_radialPending = false;
            RT_LOGF(RT_TAG_RUNTIME, "[radial] %s cancelled: same click before it opened\n",
                    RadialWhat(g_radialPendingPixl));
        }
        return button == SDL_GAMEPAD_BUTTON_LEFT_STICK || button == SDL_GAMEPAD_BUTTON_RIGHT_STICK;
    }
    if (!g_radialOpen) return false;
    if (which != g_radialPad) return true;
    if (button == click) {
        CancelRadial("same click");
    } else if (button == kConfirm) {
        ConfirmRadial();
    } else if (button == kBack) {
        CancelRadial("B");
    } else if (button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT || button == SDL_GAMEPAD_BUTTON_DPAD_DOWN) {
        g_radialSel.Step(1, RadialNowMs());
    } else if (button == SDL_GAMEPAD_BUTTON_DPAD_LEFT || button == SDL_GAMEPAD_BUTTON_DPAD_UP) {
        g_radialSel.Step(-1, RadialNowMs());
    }
    return true;
}
void DrawRadial() {
    if (!g_radialOpen) return;
    static const std::shared_ptr<GameLayout::Font> font = GameLayout::LoadFont("papermarioset_US.bfn");
    const bool gameFont = GameLayout::FontReady(font.get());
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImDrawList* list = ImGui::GetForegroundDrawList();
    const GameLayout::View view = GameLayout::GameView();
    const float k = view.scale;
    auto S = [&](float x, float y) { return ImVec2(view.centerX + x * k, view.centerY - y * k); };
    auto Txt = [&](const std::string& s, float x, float y, float size, uint32_t rgba) {
        if (!gameFont) {
            const ImU32 col = IM_COL32(rgba >> 24, (rgba >> 16) & 255, (rgba >> 8) & 255, rgba & 255);
            const float px = size * k * 0.9f;
            const ImVec2 sz = ImGui::GetFont()->CalcTextSizeA(px, FLT_MAX, 0.0f, s.c_str());
            const ImVec2 p = S(x, y);
            list->AddText(ImGui::GetFont(), px, ImVec2(p.x - sz.x * 0.5f, p.y - sz.y * 0.5f), col, s.c_str());
            return;
        }
        GameLayout::DrawText(list, view, *font, GameLayout::Utf16(s), x, y, size, rgba, rgba, 1.0f, 1, 1);
    };
    auto Measure = [&](const std::string& text, float size) {
        return gameFont ? GameLayout::MeasureText(*font, GameLayout::Utf16(text), size)
                        : ImGui::GetFont()->CalcTextSizeA(size * k * 0.9f, FLT_MAX, 0.0f, text.c_str()).x / k;
    };
    auto Fit = [&](const std::string& text, float size, float maxW) {
        return SpmRadial::FitTextSize(size, Measure(text, size), maxW);
    };
    auto Plate = [&](float x, float y, float w, float h, ImU32 fill, ImU32 border, float borderW) {
        const float rounding = std::min(h * 0.5f, 18.0f) * k;  // a plate, never an oval the text can fall out of
        list->AddRectFilled(S(x - w * 0.5f + 4.0f, y + h * 0.5f - 4.0f), S(x + w * 0.5f + 4.0f, y - h * 0.5f - 4.0f),
                            IM_COL32(0, 0, 0, 90), rounding);
        list->AddRectFilled(S(x - w * 0.5f, y + h * 0.5f), S(x + w * 0.5f, y - h * 0.5f), fill, rounding);
        list->AddRect(S(x - w * 0.5f, y + h * 0.5f), S(x + w * 0.5f, y - h * 0.5f), border, rounding, 0, borderW * k);
    };
    // A storybook page over the frozen world: the overlay menus' navy dim,
    // halftone dots like the startup cover, and a stitched paper ring.
    list->AddRectFilled(viewport->Pos, ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y),
                        IM_COL32(10, 16, 40, 165));
    for (int row = 0; row < 17; ++row)
        for (float x = -420.0f + (row % 2) * 14.0f; x <= 420.0f; x += 28.0f)
            list->AddCircleFilled(S(x, -224.0f + row * 28.0f), 2.2f * k, IM_COL32(255, 252, 240, 26), 8);
    const int count = g_radial.count;
    const SpmRadial::Layout layout = SpmRadial::LayoutFor(count);
    const float elapsed = std::chrono::duration<float>(Clock::now() - g_radialOpenedAt).count();
    // One text size for the whole ring, fitted to the longest name as
    // measured in the player's font and language: names are never clipped,
    // never hard-coded, and never a different size from their neighbours.
    std::vector<std::string> names;
    std::vector<GameLayout::Texture> icons;
    float longest = 0.0f;
    for (int i = 0; i < count; ++i) {
        names.push_back(RadialEntryName(g_radial.entries[i], g_radial.pixl));
        icons.push_back(GameLayout::LoadGameIcon(g_radial.entries[i].iconId));
        longest = std::max(longest, Measure(names.back(), layout.textSize));
    }
    const float textSize = SpmRadial::FitTextSize(layout.textSize, longest, layout.plateW - 14.0f);
    // The stitching the cards sit on: cream dashes with an ink shadow.
    constexpr float kPi = 3.14159265358979323846f;
    for (int i = 0; i < 72; i += 2) {
        const auto at = [&](int j, float dy) {
            const float a = 2.0f * kPi * float(j) / 72.0f;
            return S(std::sin(a) * layout.ringX, std::cos(a) * layout.ringY + dy);
        };
        list->AddLine(at(i, -3.0f), at(i + 1, -3.0f), IM_COL32(0, 0, 0, 80), 4.0f * k);
        list->AddLine(at(i, 0.0f), at(i + 1, 0.0f), IM_COL32(255, 252, 240, 190), 4.0f * k);
    }
    const auto Icon = [&](const GameLayout::Texture& icon, float x, float y, float size) {
        if (!icon.id || icon.width == 0 || icon.height == 0) return false;
        const float fit = size / float(std::max(icon.width, icon.height));
        const float w = float(icon.width) * fit, h = float(icon.height) * fit;
        list->AddImage(ImTextureID(icon.id), S(x - w * 0.5f, y + h * 0.5f), S(x + w * 0.5f, y - h * 0.5f),
                       ImVec2(0, 0), ImVec2(1, 1));
        return true;
    };
    const auto Card = [&](int i) {
        const float pop = SpmRadial::EaseOutBack((elapsed - float(i) * 0.018f) / 0.28f);
        if (pop <= 0.0f) return;
        const bool sel = i == g_radialSel.highlighted;
        const bool current = g_radial.entries[i].value == g_radial.current;
        const SpmRadial::Point resting = SpmRadial::EntryPoint(count, i);
        const float x = resting.x * pop, y = resting.y * pop;
        const float s = pop * (sel ? 1.07f : 1.0f);
        const float w = layout.plateW * s, h = layout.plateH * s, icon = layout.iconSize * s;
        Plate(x, y, w, h,
              sel ? IM_COL32(254, 230, 133, 255) : current ? IM_COL32(214, 230, 246, 255) : IM_COL32(255, 252, 240, 255),
              sel ? IM_COL32(220, 60, 40, 255) : IM_COL32(24, 18, 12, 255), (sel ? 5.0f : 3.5f) * s);
        const float iconY = y + h * 0.5f - icon * 0.5f - 5.0f * s;
        list->AddCircleFilled(S(x, iconY), icon * 0.56f * k,
                              sel ? IM_COL32(255, 252, 240, 255) : IM_COL32(236, 228, 210, 255), 32);
        list->AddCircle(S(x, iconY), icon * 0.56f * k, IM_COL32(170, 200, 230, 160), 32, 2.0f * k);
        if (Icon(icons[size_t(i)], x, iconY, icon)) {
            Txt(names[size_t(i)], x, y - h * 0.5f + (h - icon - 5.0f * s) * 0.5f, textSize * s, 0x18120CFFu);
        } else {  // no icon set on this disc: the name takes the whole card
            Txt(names[size_t(i)], x, y, textSize * s, 0x18120CFFu);
        }
        if (current) {  // the one in use, pinned to the top edge of its card
            list->AddCircleFilled(S(x, y + h * 0.5f), 6.0f * s * k, IM_COL32(220, 60, 40, 255), 16);
            list->AddCircleFilled(S(x - 1.5f * s, y + h * 0.5f + 1.5f * s), 2.0f * s * k, IM_COL32(255, 252, 240, 255), 8);
        }
    };
    for (int i = 0; i < count; ++i)
        if (i != g_radialSel.highlighted) Card(i);
    // The centre card, ruled like Options with its yellow title tab: the
    // highlighted icon large, its name at reading size, and the buttons.
    const float centrePop = SpmRadial::EaseOutBack(elapsed / 0.30f);
    if (centrePop > 0.0f) {
        const float s = centrePop, w = SpmRadial::kCentreW * s, h = SpmRadial::kCentreH * s;
        Plate(0.0f, 0.0f, w, h, IM_COL32(255, 252, 240, 255), IM_COL32(24, 18, 12, 255), 5.0f * s);
        for (float ly = -44.0f; ly <= 44.0f; ly += 22.0f)
            list->AddLine(S(-w * 0.5f + 12.0f * s, ly * s), S(w * 0.5f - 12.0f * s, ly * s),
                          IM_COL32(170, 200, 230, 90), 2.0f * k);
        const int chosen = g_radialSel.highlighted;
        list->AddCircleFilled(S(0.0f, 20.0f * s), 31.0f * s * k, IM_COL32(236, 228, 210, 255), 40);
        list->AddCircle(S(0.0f, 20.0f * s), 31.0f * s * k, IM_COL32(170, 200, 230, 180), 40, 2.0f * k);
        Icon(icons[size_t(chosen)], 0.0f, 20.0f * s, 56.0f * s);
        const std::string name = names[size_t(chosen)];
        Txt(name, 0.0f, -24.0f * s, Fit(name, 25.0f, SpmRadial::kCentreW - 18.0f) * s, 0x18120CFFu);
        const bool inUse = g_radial.entries[chosen].value == g_radial.current;
#if SPM_TOUCH_UI
        const std::string buttons = g_radialPad == 0 ? (inUse ? "in use" : "tap to choose")
                                    : inUse          ? "in use    B back"
                                                     : "A choose    B back";
#else
        const std::string buttons = inUse ? "in use    B back" : "A choose    B back";
#endif
        Txt(buttons, 0.0f, -50.0f * s, Fit(buttons, 13.0f, SpmRadial::kCentreW - 18.0f) * s,
            inUse ? 0xDC3C28FFu : 0x6A5A48FFu);
        Plate(0.0f, h * 0.5f, 104.0f * s, 30.0f * s, IM_COL32(255, 214, 64, 255), IM_COL32(24, 18, 12, 255), 4.0f * s);
        Txt(g_radial.pixl ? "Pixls" : "Heroes", 0.0f, h * 0.5f, 18.0f * s, 0x18120CFFu);
    }
    Card(g_radialSel.highlighted);  // last, so the lifted card sits over the ring
}

void ApplyInputBlockState() {
    // The startup cover is NOT in this list on purpose. It stays up for the whole logo
    // sequence (sequence 0), and that sequence skips its long stages on a button press:
    // with the cover blocking input, KPAD handed the game zeroed samples for the entire
    // boot (the [bootinput] diagnostic logged hold 0 on every read until the title), so
    // no press could ever shorten the roughly 33 s wait. The cover owns no input; its
    // dismiss press is the same press the game is waiting for.
    const bool blocked = controller_mapping_wizard::IsActive() || g_rebind.active ||
                         g_exitPromptOpen || OverlayMenuVisible() || g_optOpen || g_radialOpen.load();
    PADBlockInput(blocked);
    InputBindings::SetInputBlocked(blocked);
}
} // namespace

void InitializeRuntimeSettings() noexcept {
    Updater::Start();
    PAD_HLE_SetRumbleEnabled(g_rumbleEnabled);
    InputBindings::Reload();
    controller_mapping_wizard::LoadPersistedMappings();
    ApplyConfiguredMappings();
    AudioBackend::Instance().SetMasterVolume(static_cast<float>(g_audioVolumePercent) / 100.0f);
    AudioBackend::Instance().SetMuted(g_audioMuted);
    MusicAttenuation::SetMusicVolume(static_cast<float>(g_musicVolumePercent) / 100.0f);
    MusicAttenuation::SetSoundEffectsVolume(static_cast<float>(g_soundEffectsVolumePercent) / 100.0f);
    MusicAttenuation::SetUiVolume(static_cast<float>(g_uiVolumePercent) / 100.0f);
    MusicAttenuation::SetVoicesVolume(static_cast<float>(g_voicesVolumePercent) / 100.0f);
    MusicAttenuation::SetEnabled(g_attenuateMusicWhenMediaPlays);
    RuntimeGameGraphicsOptions::SetDisabledPostProcessingPaths(g_disabledPostProcessingPaths);
#if defined(__APPLE__)
    aurora_set_metalfx_spatial(g_metalFxSpatialUpscaling);
#endif
    const uint32_t targetFps = kFrameInterpolationTargetFps[static_cast<size_t>(g_frameInterpolationMode)];
    LimitResolutionForFrameRate();
    aurora_set_frame_interpolation_fps(targetFps);
    AuroraSetTexturePatches(RuntimeConfigFile::SpinningCoins(true));
    aurora_set_vsync(g_vsync.load());
    aurora_set_display_mode(static_cast<AuroraDisplayMode>(g_displayMode));
    g_displayMode = static_cast<int>(aurora_get_display_mode());
    aurora_set_disable_copy_filter(g_disableCopyFilter);
#if SPM_TOUCH_UI
    swdk::diag_init();
#endif
#if SPM_PORT_UI
    aurora_set_crt_filter(g_crtFilter);
    aurora_set_crt_vignette(g_crtVignette);
#endif
    aurora_set_skip_unready_pipelines(g_skipUnreadyPipelines);
    g_strapInputAccepted.store(false, std::memory_order_relaxed);
    g_startupDismissFrame.store(UINT64_MAX, std::memory_order_relaxed);
    g_bootShadersReady.store(false, std::memory_order_relaxed);
    g_bootShaderNotice = false;
    g_bootShaderWaitStart = {};
    PADBlockInput(false);
    InputBindings::SetInputBlocked(false);
}

void HandleEvents(const AuroraEvent* events) noexcept {
    if (!events) {
        return;
    }
    for (const AuroraEvent* ev = events; ev->type != AURORA_NONE; ++ev) {
        if (ev->type == AURORA_CONTROLLER_ADDED || ev->type == AURORA_CONTROLLER_REMOVED) {
            g_configuredControllerIndices.fill(std::numeric_limits<int32_t>::min());
        }
        if (ev->type != AURORA_SDL_EVENT) {
            continue;
        }
        controller_mapping_wizard::HandleSdlEvent(ev->sdl);
        if (ev->sdl.type == SDL_EVENT_GAMEPAD_REMOVED && ev->sdl.gdevice.which == g_radialPad) {
            if (g_radialPending) {
                SpmMapSweep::CancelRadialSnapshot();
                g_radialPending = false;
            }
            CancelRadial("controller disconnected");
        }
        if (g_rebind.active && (IsToggleKey(ev->sdl, SDL_SCANCODE_BACKSPACE) ||
                                IsToggleKey(ev->sdl, SDL_SCANCODE_DELETE))) {
            CompleteRebind(g_rebind.kind == RebindKind::Controller ? PAD_NATIVE_BUTTON_DISABLED
                                                                  : static_cast<uint32_t>(PAD_KEY_INVALID));
        }
        // NSMBW: F11 toggles between a window and borderless fullscreen (saved like the F10 bar's
        // Display mode).
        if (!g_rebind.active && IsToggleKey(ev->sdl, SDL_SCANCODE_F11)) {
            const AuroraDisplayMode mode = aurora_get_display_mode() == AURORA_DISPLAY_MODE_WINDOWED
                                               ? AURORA_DISPLAY_MODE_BORDERLESS
                                               : AURORA_DISPLAY_MODE_WINDOWED;
            aurora_set_display_mode(mode);
            g_displayMode = static_cast<int>(aurora_get_display_mode());
            RuntimeConfigFile::SetDisplayMode(std::string(kDisplayModeConfigNames[static_cast<size_t>(g_displayMode)]));
        }
        if (!g_rebind.active && IsToggleKey(ev->sdl, SDL_SCANCODE_F10)) {
#if SPM_PORT_UI
            // The gamepad shim turns a hold of Minus into F10: that toggles
            // the Options menu, the port's only menu.
            RequestOptionsToggle();
#else
            if (g_topBarVisible) {
                SetTopBarVisible(false);
            } else {
                RequestOptionsToggle();
            }
#endif
            ApplyInputBlockState();
        }
        // The stick clicks cycle without a menu: left the character, right the Pixl.
        // The Guide button opens Options (no Switch button maps to it; held Minus is
        // the console's way in). While a binding capture is up the clicks are the
        // capture's own gestures (CompleteRebind), and while Options is open the
        // game is frozen, so neither cycle may fire then.
        if (ev->sdl.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && !g_rebind.active &&
            !RadialButton(ev->sdl.gbutton.button, ev->sdl.gbutton.which)) {
            const bool cyclesFree = !g_optOpen && !g_exitPromptOpen && g_optPadCapture < 0 &&
                                    g_optGamepadCapture < 0 && Keybinds::Capturing() < 0 &&
                                    !controller_mapping_wizard::IsActive();
            if (ev->sdl.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE) {
                RequestOptionsToggle();
            } else if (cyclesFree && ev->sdl.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_STICK) {
                if (g_stickClickRadial) {
                    BeginRadial(false, ev->sdl.gbutton.which);
                } else {
                    SpmMapSweep::CycleCharacter();  // issue #46: swap character without a menu
                }
            } else if (cyclesFree && ev->sdl.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_STICK) {
                if (g_stickClickRadial) {
                    BeginRadial(true, ev->sdl.gbutton.which);
                } else {
                    SpmMapSweep::CyclePixl();
                }
            }
        }
        if (ev->sdl.type == SDL_EVENT_KEY_DOWN && !ev->sdl.key.repeat && ev->sdl.key.scancode == SDL_SCANCODE_V &&
            !g_rebind.active && Keybinds::Capturing() < 0 && !g_optOpen && !g_radialOpen && !g_radialPending) {
            SpmMapSweep::CycleCharacter();
        }
        if (!g_rebind.active && g_muteHotkey != PAD_KEY_INVALID &&
            IsToggleKey(ev->sdl, static_cast<SDL_Scancode>(g_muteHotkey))) {
            g_audioMuted = !g_audioMuted;
            AudioBackend::Instance().SetMuted(g_audioMuted);
            RuntimeConfigFile::SetAudioMuted(g_audioMuted);
        }
        // NSMBW: Escape is the game's + (its pause menus, Keybinds); here it only closes the F10 bar
        // or the quit prompt.
        if (!g_rebind.active && IsToggleKey(ev->sdl, SDL_SCANCODE_ESCAPE)) {
            if (g_exitPromptOpen) {
                g_exitPromptOpen = false;
            } else if (g_optOpen) {
                g_optEvents |= kOptBack;
            } else if (OverlayMenuVisible()) {
                SetTopBarVisible(false);
            }
            ApplyInputBlockState();
        }
        if (IsMouseActivity(ev->sdl)) {
            g_lastMouseActivity = Clock::now();
        }
    }
}

// "Is the settings menu open", for weak consumers outside this file. On
// Switch it reports the Options menu's visibility; elsewhere the top
// bar's. (The Switch gamepad shim once polled this once per pump for its
// menu navigation filter; that filter is gone with the bar it fed. The
// question stays here because this file owns the seams that drive the menu.)
extern "C" int spm_settings_menu_open(void) { return OverlayMenuVisible() ? 1 : 0; }

bool g_spinningCoins = RuntimeConfigFile::SpinningCoins(true);

void SetSpinningCoins(bool enabled) noexcept {
    g_spinningCoins = enabled;
    AuroraSetTexturePatches(enabled);
    RuntimeConfigFile::SetSpinningCoins(enabled);
}

bool SpinningCoins() noexcept {
    return g_spinningCoins;
}

void SetShowFps(bool show) noexcept {
    g_showFps = show;
    RuntimeConfigFile::SetShowFps(show);
}

bool ShowFps() noexcept {
    return g_showFps;
}

void SetVSync(bool enabled) noexcept {
    g_vsync.store(enabled);
    aurora_set_vsync(enabled);
    RuntimeConfigFile::SetVSync(enabled);
}

bool VSync() noexcept {
    return g_vsync.load(std::memory_order_relaxed);
}

void SetFrameGraph(bool show) noexcept {
    g_frameGraph = show;
    RuntimeConfigFile::SetFrameGraph(show);
}

bool FrameGraph() noexcept {
    return g_frameGraph;
}

void SetRenderScale(float scale) noexcept {
    SetResolutionScale(scale);
}

float RenderScale() noexcept {
    return g_resolutionScale;
}

void SetAspect(int32_t mode) noexcept {
    SetAspectMode(mode);
}

int32_t Aspect() noexcept {
    return DisplaySettings::Latest().aspect;
}

void ReleaseControllers() noexcept {
    // Aurora drives the LED white on first PADRead and never clears it, and the
    // exit paths terminate the process outright, so do it here.
    bool queued = false;
    for (uint32_t port = 0; port < PAD_MAX_CONTROLLERS; ++port) {
        const s32 index = PADGetIndexForPort(port);
        if (index < 0) continue;
        if (SDL_Gamepad* pad = PADGetSDLGamepadForIndex(static_cast<u32>(index))) {
            SDL_SetGamepadLED(pad, 0, 0, 0);
            queued = true;
        }
    }
    constexpr std::array<uint32_t, PAD_MAX_CONTROLLERS> stopAll{
        PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD};
    PADControlAllMotors(stopAll.data());
    // SDL hands LED and rumble reports to its own HIDAPI sender thread rather
    // than writing them here, so without this the process dies before the
    // controller ever receives them.
    if (queued) SDL_Delay(120);
}

// New Super Paper Bros.: the game's Controls screen (- button) shows a 3D Wii Remote with bubbles pointing at its
// buttons. With a controller in use, this draws a controls panel over it instead: a picture of that controller with a
// badge at every button seat and a callout for each action the game's screen is showing, in the game's own font.
// The badges are the buttons' own letters and never move; the callouts follow the player's live bindings.
// The remote's textures are hidden and
// Aurora reports which of that screen's parts are drawn (UserData/button_icons/<style>/marker<N>,
// tools/make-button-icons.py): marker 1 = the remote (the screen is up), 2-6 = the Move, Flip, Jump, Use a Pixl and
// Use Tippi bubbles.
// How long the panel stays up, fading out, after the game's screen starts
// closing: the game's screen keeps closing after this panel would drop, and
// in that window the remote's button faces sit uncovered (the model body
// already renders as nothing). Holding the opaque card through a short fade
// covers the window. The panel never blocks game input, so the hold costs
// no input feel. 1250 ms, not the original 250: at 250 the game's own menu
// remnants were still visible as the panel dropped (seen on hardware, Nov 10), so the
// hold now lasts a second longer.
constexpr int kControlsPanelCloseHoldMs = 1250;

void DrawControlsPanel() {
    const int style = aurora_button_icon_style();
    static double shownSince = -1.0;
    static bool seen[8] = {};  // actions shown since the screen opened (bubbles slide in one after another)
    static double closeStarted = -1.0;   // the close hold: when it began (ImGui time, shownSince's clock); -1 = not closing
    static float closeStartAlpha = 0.0f; // the fade-in alpha the panel had when the hold began
    static int closeStyle = -1;          // the style the closing panel was showing
    // The screen is up while the remote's body (marker 1) and its Move bubble (marker 2, on every version of it) are
    // drawn: either alone also appears elsewhere, and a panel opened there could not be closed (issue #7).
    const bool screenUp = aurora_button_icon_marker(1) && (seen[2] || aurora_button_icon_marker(2));
    // A new press of - or 1 hides the panel until the screen goes: both close the game's screen, and if the panel
    // ever opens over something else (issue #7, a Switch Pro report) the player can still get rid of it.
    static bool dismissed = false;
    static uint32_t prevButtons = 0;
    const uint32_t buttons = VirtualRemote::LastButtons();
    constexpr uint32_t kCloseButtons = 0x1000 | 0x0200;  // WPAD -, 1
    if (screenUp && shownSince >= 0.0 && ImGui::GetTime() - shownSince > 0.3 && (buttons & ~prevButtons & kCloseButtons) != 0)
        dismissed = true;
    prevButtons = buttons;
    if (!screenUp) dismissed = false;
    const auto dropPanel = [&]() {
        if (shownSince >= 0.0)  // closed: what it showed (diagnoses a missing callout)
            std::fprintf(stderr, "[controls panel] style %d showed move %d flip %d jump %d pixl %d tippi %d\n",
                         closeStarted >= 0.0 ? closeStyle : style, seen[2], seen[3], seen[4], seen[5], seen[6]);
        shownSince = -1.0;
        closeStarted = -1.0;
        std::fill(std::begin(seen), std::end(seen), false);
    };
    // States: up (screenUp), closing (the hold below), down (shownSince < 0).
    // A dismissal drops at once, as shipped: it reaches the drop through the
    // dismissed term, never through the hold. An invalid style likewise drops
    // at once, and a panel that never showed never enters the hold at all.
    bool holdDrawing = false;
    if (!dismissed && style >= 0 && style <= 2 && !screenUp && shownSince >= 0.0 &&
        (closeStarted < 0.0 || style == closeStyle)) {
        const double now = ImGui::GetTime();
        if (closeStarted < 0.0) {
            closeStarted = now;
            closeStyle = style;
            closeStartAlpha = std::min(1.0f, static_cast<float>(now - shownSince) / 0.2f);
        }
        if ((now - closeStarted) * 1000.0 < kControlsPanelCloseHoldMs)
            holdDrawing = true;  // keep drawing this frame, fading out (alpha below)
        else {
            dropPanel();  // the [controls panel] line fires here, at the final drop
            return;
        }
    } else if (style < 0 || style > 2 || !screenUp || dismissed) {
        dropPanel();
        return;
    }
    if (!holdDrawing && closeStarted >= 0.0) {
        // The screen re-opened during the hold: cancel it and resume as up,
        // restarting the fade-in clock at the captured alpha so a panel that
        // was still fading in resumes from there instead of jumping ahead.
        shownSince = ImGui::GetTime() - static_cast<double>(closeStartAlpha) * 0.2;
        closeStarted = -1.0;
    }
    if (shownSince < 0.0) shownSince = ImGui::GetTime();
    for (int m = 2; m <= 6; ++m) seen[m] = seen[m] || aurora_button_icon_marker(m);
    seen[7] = true;  // Stylish moves (shake): not on the game's screen, always worth showing
    const float alpha =
        holdDrawing
            ? closeStartAlpha *
                  std::max(0.0f, 1.0f - static_cast<float>((ImGui::GetTime() - closeStarted) * 1000.0 /
                                                           kControlsPanelCloseHoldMs))  // the hold's fade out
            : std::min(1.0f, static_cast<float>(ImGui::GetTime() - shownSince) / 0.2f);  // fade in

    struct Sprite { ImTextureID id{}; float aspect = 1.0f; };
    struct Style {
        bool loaded = false;
        Sprite pad, icons[8];
        // buttons.txt: where each named button sits on the picture, for the seats the
        // picture actually shows. The per-button art itself is the shared Kenney cache
        // (ButtonIconFor), so the badges, the callouts and Options can never disagree.
        // Only the generated Switch set ships either; other styles keep text.
        ImVec2 buttonSpots[12];
        bool buttonSpotLoaded[12] = {};
    };
    static const char* const kButtonNames[12] = {"a", "b", "x", "y", "rightshoulder", "righttrigger",
                                                 "leftstick", "rightstick", "dpup", "dpdown",
                                                 "dpleft", "dpright"};
    static Style styles[3];
    static const char* const kActions[8] = {"", "", "move", "flip", "jump", "pixl", "tippi", "stylish"};
    Style& st = styles[style];
    if (!st.loaded) {
        st.loaded = true;
        static const char* const kNames[3] = {"xbox", "playstation", "nintendo"};
        const auto dir = RuntimeConfigFile::ApplicationDataDirectory() / "button_icons" / kNames[style];
        const auto load = [](const std::filesystem::path& path) {
            Sprite sp;
            uint32_t w = 0, h = 0;
            if (uint8_t* rgba = aurora_load_png_rgba(RuntimeConfigFile::PathToUtf8(path).c_str(), &w, &h)) {
                sp.id = aurora_imgui_add_texture(w, h, rgba);
                sp.aspect = static_cast<float>(w) / static_cast<float>(h);
                std::free(rgba);
            }
            return sp;
        };
        st.pad = load(dir / "controller.png");
        for (int m = 2; m <= 7; ++m) st.icons[m] = load(dir / "ui" / (std::string(kActions[m]) + ".png"));
        std::string name;
        float fx = 0.0f, fy = 0.0f;
        std::ifstream buttons(dir / "buttons.txt");
        while (buttons >> name >> fx >> fy)
            for (int b = 0; b < 12; ++b)
                if (name == kButtonNames[b]) {
                    st.buttonSpots[b] = ImVec2(fx, fy);
                    st.buttonSpotLoaded[b] = true;
                }
    }
    // The rebuild (mockup layout, live truth): one resolved model
    // (controls_model.h) in both looks, same bounds, content, fixed
    // callout slots and fades; Notebook changes chrome only. Example
    // bindings in any drawing are never read: every tag comes from the
    // live bindings, as the Kenney icon where the set has truthful art
    // (ZR is ZR, never R) and a text tag where it does not, only an
    // empty action reads not set,
    // and a leader line is drawn only to a seat that is actually known.
    // Missing controller art keeps the whole text panel.
    EnsureControlsUsable(style);
    const controls_model::Bindings binds = BindingsFor(style);
#if SPM_PORT_UI
    const bool notebook = style == 2 && RuntimeConfigFile::MenuNotebook(SPM_TOUCH_UI);
#else
    const bool notebook = false;
#endif
    const ControlsPadForm form = ControlsPadFormNow();
    static const std::shared_ptr<GameLayout::Font> font = GameLayout::LoadFont("papermarioset_US.bfn");
    const bool gameFont = GameLayout::FontReady(font.get());
    const GameLayout::View view = GameLayout::GameView();
    const auto at = [&](float x, float y) { return ImVec2(view.centerX + x * view.gameScaleX, view.centerY - y * view.scale); };
    const auto a = [&](int v) { return static_cast<int>(v * alpha); };
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    const auto text = [&](const char* s, float x, float y, float size, uint32_t rgba, int originH) {
        if (gameFont) {
            const uint32_t c = (rgba & 0xFFFFFF00u) | static_cast<uint32_t>(a(rgba & 0xFF));
            GameLayout::DrawText(list, view, *font, GameLayout::Utf16(s), x, y, size, c, c, 1.0f, originH, 1);
        } else {
            const ImVec2 p = at(x, y);
            const float w = ImGui::CalcTextSize(s).x;
            list->AddText(ImVec2(p.x - (originH == 1 ? w / 2 : originH == 2 ? w : 0.0f), p.y - ImGui::GetTextLineHeight() / 2),
                          IM_COL32(rgba >> 24, (rgba >> 16) & 0xFF, (rgba >> 8) & 0xFF, a(rgba & 0xFF)), s);
        }
    };
    const auto textWidth = [&](const std::string& s, float size) {
        return gameFont ? GameLayout::MeasureText(*font, GameLayout::Utf16(s), size)
                        : ImGui::CalcTextSize(s.c_str()).x / view.scale;
    };
    const auto fit = [&](const std::string& s, float size, float maxW) {
        const float w = textWidth(s, size);
        return w > maxW && w > 0.0f ? size * maxW / w : size;
    };
    const auto labels = [&](const std::vector<std::string>& names, const char* sep = "/") {
        std::string out;
        for (const std::string& n : names) {
            if (!out.empty()) out += sep;
            out += GamepadBindingLabel(n, style);
        }
        return out;
    };
    const ImU32 ink = IM_COL32(24, 18, 12, a(255));

    // Page: the current outer bounds and opaque coverage in both looks.
    list->AddRectFilled(at(-380.0f, 193.0f), at(404.0f, -230.0f), IM_COL32(0, 0, 0, a(90)), 22.0f * view.scale);
    list->AddRectFilled(at(-392.0f, 205.0f), at(392.0f, -218.0f), IM_COL32(255, 252, 240, a(255)), 22.0f * view.scale);
    if (notebook) {
        for (float ly = 142.0f; ly > -200.0f; ly -= 26.0f)
            list->AddLine(at(-374.0f, ly), at(374.0f, ly), IM_COL32(170, 200, 230, a(90)), 1.5f * view.scale);
        list->AddLine(at(-358.0f, 199.0f), at(-358.0f, -212.0f), IM_COL32(230, 120, 120, a(150)), 2.0f * view.scale);
    }
    list->AddRect(at(-392.0f, 205.0f), at(392.0f, -218.0f), ink, 22.0f * view.scale, 0, 4.0f * view.scale);
    static const char* const kPadNames[3] = {"Xbox controller", "PlayStation controller", "Nintendo Switch controller"};
    const std::string padName = form == ControlsPadForm::Handheld ? "Handheld"
                                : form == ControlsPadForm::Gamepad ? "Pro Controller style"
                                : form == ControlsPadForm::JoyDual ? "Paired Joy-Cons" : kPadNames[style];
    if (notebook) {
        // Yellow tab drawn over the page, wholly inside it: fully legible.
        list->AddRectFilled(at(-372.0f, 200.0f), at(-212.0f, 164.0f), IM_COL32(255, 214, 64, a(255)), 12.0f * view.scale);
        list->AddRect(at(-372.0f, 200.0f), at(-212.0f, 164.0f), ink, 12.0f * view.scale, 0, 3.0f * view.scale);
        text("Controls", -292.0f, 182.0f, 24.0f, 0x18120CFFu, 1);
        text(padName.c_str(), -192.0f, 186.0f, fit(padName, 20.0f, 300.0f), 0x2A5AB0FFu, 0);
        ImVec2 pts[64];
        int n = 0;
        const float sw = std::min(300.0f, textWidth(padName, 20.0f) + 10.0f);
        for (float x = 0.0f; x <= sw && n < 64; x += 5.0f) pts[n++] = at(-192.0f + x, 170.0f + 3.0f * std::sin(x / 9.0f));
        list->AddPolyline(pts, n, IM_COL32(42, 90, 176, a(255)), 0, 2.0f * view.scale);
        text("Your buttons right now", 372.0f, 182.0f, 13.0f, 0x6E6152FFu, 2);
    } else {
        text("Controls", -360.0f, 182.0f, 26.0f, 0x18120CFFu, 0);
        text(padName.c_str(), 360.0f, 182.0f, 15.0f, 0x6A5A48FFu, 2);
        list->AddLine(at(-360.0f, 160.0f), at(360.0f, 160.0f), IM_COL32(24, 18, 12, a(60)), 1.5f * view.scale);
    }

    // Picture and known seats. Generic: the shipped controller art and the
    // seats buttons.txt actually names (face buttons, R's top edge, both
    // sticks and the measured D-pad; L, ZL, ZR, Plus, Minus and Home are
    // not in this picture, so no seat is invented for them), minus
    // righttrigger even when a stale buttons.txt still names it at R's
    // spot, so a ZR line there can never lie. Handheld, only when the
    // form hook says so: a code-drawn slab whose seats this code defines.
    constexpr float kPadW = 270.0f, kPadCX = 0.0f, kPadCY = 28.0f;
    const float padH = st.pad.id && st.pad.aspect > 0.0f ? kPadW / st.pad.aspect : 150.0f;
    std::vector<std::pair<std::string, ImVec2>> seats;  // layout units
    const auto seatOf = [&](const std::string& name, ImVec2& out) {
        for (const auto& [n, p] : seats)
            if (n == name) { out = p; return true; }
        return false;
    };
    if (form == ControlsPadForm::Handheld) {
        list->AddRectFilled(at(-148.0f, 108.0f), at(148.0f, -42.0f), IM_COL32(255, 255, 255, a(255)), 40.0f * view.scale);
        list->AddRect(at(-148.0f, 108.0f), at(148.0f, -42.0f), ink, 40.0f * view.scale, 0, 3.0f * view.scale);
        list->AddRectFilled(at(-78.0f, 98.0f), at(78.0f, -32.0f), IM_COL32(43, 56, 67, a(255)), 8.0f * view.scale);
        const auto disc = [&](float x, float y, float r, const char* s) {
            list->AddCircleFilled(at(x, y), r * view.scale, IM_COL32(255, 255, 255, a(255)));
            list->AddCircle(at(x, y), r * view.scale, ink, 0, 2.0f * view.scale);
            if (*s) text(s, x, y, 11.0f, 0x18120CFFu, 1);
        };
        const auto pill = [&](float x, float y, const char* s) {
            list->AddRectFilled(at(x - 24.0f, y + 8.0f), at(x + 24.0f, y - 8.0f), IM_COL32(239, 231, 214, a(255)), 7.0f * view.scale);
            list->AddRect(at(x - 24.0f, y + 8.0f), at(x + 24.0f, y - 8.0f), ink, 7.0f * view.scale, 0, 2.0f * view.scale);
            text(s, x, y, 10.0f, 0x18120CFFu, 1);
        };
        pill(-108.0f, 124.0f, "ZL"); pill(108.0f, 124.0f, "ZR");
        pill(-108.0f, 108.0f, "L"); pill(108.0f, 108.0f, "R");
        disc(-112.0f, 62.0f, 17.0f, ""); disc(112.0f, 8.0f, 15.0f, "");
        disc(-112.0f, 8.0f, 15.0f, "+");  // D-pad seat
        disc(-88.0f, 92.0f, 8.0f, "-"); disc(88.0f, 92.0f, 8.0f, "+");
        disc(112.0f, 82.0f, 11.0f, "X"); disc(112.0f, 42.0f, 11.0f, "B");
        disc(92.0f, 62.0f, 11.0f, "Y"); disc(132.0f, 62.0f, 11.0f, "A");
        seats = {{"lefttrigger", {-108, 124}}, {"righttrigger", {108, 124}}, {"leftshoulder", {-108, 108}},
                 {"rightshoulder", {108, 108}}, {"leftstick", {-112, 62}}, {"rightstick", {112, 8}},
                 {"back", {-88, 92}}, {"start", {88, 92}}, {"y", {112, 82}}, {"a", {112, 42}},
                 {"x", {92, 62}}, {"b", {132, 62}}, {"dpup", {-112, 8}}, {"dpdown", {-112, 8}},
                 {"dpleft", {-112, 8}}, {"dpright", {-112, 8}}};
    } else if (st.pad.id) {
        list->AddImage(st.pad.id, at(kPadCX - kPadW / 2, kPadCY + padH / 2), at(kPadCX + kPadW / 2, kPadCY - padH / 2),
                       ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, a(255)));
        for (int b = 0; b < 12; ++b) {
            if (!st.buttonSpotLoaded[b] || std::string(kButtonNames[b]) == "righttrigger") continue;
            seats.push_back({kButtonNames[b],
                             ImVec2(kPadCX - kPadW / 2 + st.buttonSpots[b].x * kPadW,
                                    kPadCY + padH / 2 - st.buttonSpots[b].y * padH)});
        }
        // Fixed seat badges (identity, never an action): the plain sticks,
        // never the press art a binding click means, the whole D-pad at its
        // measured seat, and the four printed face letters. No shoulder or
        // system badge: this picture does not show those buttons.
        static const struct {
            const char* seat;
            const char* token;
            float size;
        } kSeatBadges[] = {{"leftstick", "leftstick_plain", 36.0f}, {"rightstick", "rightstick_plain", 36.0f},
                           {"dpup", "dpad", 34.0f}, {"y", "y", 30.0f}, {"x", "x", 30.0f},
                           {"a", "a", 30.0f}, {"b", "b", 30.0f}};
        for (const auto& badge : kSeatBadges) {
            ImVec2 p;
            if (!seatOf(badge.seat, p)) continue;
            const float size = badge.size;
            const ButtonIcon& icon = ButtonIconFor(style, badge.token);
            if (icon.id) {
                const float w = size * icon.aspect;
                list->AddCircleFilled(at(p.x, p.y), size * 0.54f * view.scale, ink);
                list->AddImage(icon.id, at(p.x - w / 2, p.y + size / 2), at(p.x + w / 2, p.y - size / 2),
                               ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, a(255)));
            } else {
                const std::string label = GamepadBindingLabel(badge.seat, style);
                if (label.size() != 1) continue;
                list->AddCircleFilled(at(p.x, p.y), size / 2 * view.scale, IM_COL32(255, 255, 255, a(255)));
                list->AddCircle(at(p.x, p.y), size / 2 * view.scale, ink, 0, 2.0f * view.scale);
                text(label.c_str(), p.x, p.y, 14.0f, 0x18120CFFu, 1);
            }
        }
    } else {
        text("Controller picture not found", 0.0f, 40.0f, 14.0f, 0x6E6152FFu, 1);
        text("Your buttons are listed either side.", 0.0f, 18.0f, 12.0f, 0x6E6152FFu, 1);
    }

    // Fixed callout slots; only tags and the leader line move with a remap.
    // Bubble gating is preserved: Flip, Jump, Pixl and Tippi appear as the
    // game reveals them, Shake is always in the note below.
    // One tag: the live input token for its Kenney icon, the text label a
    // missing icon falls back to, and a word either side of the icon where
    // the gesture needs one (hold Minus, a stick click). The fallback text
    // is the three joined, so no surface loses the gesture with the art.
    struct Tag {
        std::string token;
        std::string label;
        std::string before;
        std::string after;
    };
    struct Callout { std::string title; std::vector<Tag> tags; std::vector<std::string> seatNames; bool show = true; };
    const auto actionTags = [&](int action) {
        std::vector<Tag> out;
        for (const std::string& n : binds[size_t(action)]) out.push_back({n, GamepadBindingLabel(n, style), "", ""});
        if (out.empty()) out.push_back({"", "not set", "", ""});
        return out;
    };
    // A stick direction sits at its stick's seat; every other input at its
    // own, where the picture has one.
    const auto seatNamesFor = [&](int action) {
        std::vector<std::string> out;
        for (const std::string& n : binds[size_t(action)])
            out.push_back(n.rfind("leftx", 0) == 0 || n.rfind("lefty", 0) == 0   ? "leftstick"
                          : n.rfind("rightx", 0) == 0 || n.rfind("righty", 0) == 0 ? "rightstick"
                                                                                     : n);
        return out;
    };
    const char* mode = g_stickClickRadial ? "Radial" : "Cycle";
    std::vector<Tag> moveTags = {{"leftstick_plain", "Left stick", "", ""}};
    {
        bool dpad = false;
        std::vector<std::string> extra;
        for (int action = 0; action < 4; ++action)
            for (const std::string& n : binds[size_t(action)]) {
                if (n.rfind("dp", 0) == 0) dpad = true;
                // The left stick's own axes are the plain stick above;
                // anything else bound to movement is named, left side or not.
                else if (n.rfind("leftx", 0) != 0 && n.rfind("lefty", 0) != 0 &&
                         !controls_model::Has(extra, n))
                    extra.push_back(n);
            }
        if (dpad) moveTags.push_back({"dpad", "D-pad", "", ""});
        for (const std::string& n : extra) moveTags.push_back({n, GamepadBindingLabel(n, style), "", ""});
    }
    const std::vector<Callout> left = {
        {"Controls screen", actionTags(11), seatNamesFor(11)},
        {"Move", moveTags, {"leftstick"}, seen[2]},
        {std::string("Switch character (") + mode + ")", {{"leftstick", "L3", "", "click"}}, {"leftstick"}},
#if SPM_PORT_UI
        {"Options", {{"back", "Minus", "hold", ""}}, {"back"}},
#endif
    };
    const std::vector<Callout> right = {
        {"Flip / Use Tippi", actionTags(6), seatNamesFor(6), seen[3]},
        {"Jump / Confirm", actionTags(4), seatNamesFor(4), seen[4]},
        {"Use a Pixl / Cancel", actionTags(5), seatNamesFor(5), seen[5]},
        {"Pause menu", actionTags(10), seatNamesFor(10)},
        {std::string("Switch Pixl (") + mode + ")", {{"rightstick", "R3", "", "click"}}, {"rightstick"}},
    };
    const auto drawCallouts = [&](const std::vector<Callout>& items, bool isRight) {
        static const float kLeftY[4] = {122.0f, 66.0f, 10.0f, -46.0f};
        static const float kRightY[5] = {132.0f, 84.0f, 36.0f, -12.0f, -60.0f};
        const float x0 = isRight ? 172.0f : -348.0f;
        for (size_t i = 0; i < items.size(); ++i) {
            const Callout& co = items[i];
            if (!co.show) continue;  // gated slot stays empty; nothing reflows
            const float y = isRight ? kRightY[i] : kLeftY[i];
            // Leader line to the first bound seat actually known, red dot.
            for (const std::string& n : co.seatNames) {
                ImVec2 p;
                if (!seatOf(n, p)) continue;
                list->AddLine(at(isRight ? 164.0f : -164.0f, y + 6.0f), at(p.x, p.y),
                              IM_COL32(24, 18, 12, a(140)), 1.4f * view.scale);
                list->AddCircleFilled(at(p.x, p.y), 5.0f * view.scale, IM_COL32(220, 60, 40, a(255)));
                list->AddCircle(at(p.x, p.y), 5.0f * view.scale, IM_COL32(255, 255, 255, a(255)), 0, 1.5f * view.scale);
                break;
            }
            text(co.title.c_str(), x0, y + 17.0f, fit(co.title, 16.0f, 196.0f), 0x18120CFFu, 0);
            float tx = x0, ty = y - 9.0f;
            for (const Tag& tag : co.tags) {
                const bool unset = tag.label == "not set";
                const float iconW = unset ? 0.0f : ButtonIconWidth(style, tag.token, 22.0f);
                const std::string words = (tag.before.empty() ? "" : tag.before + " ") + tag.label +
                                          (tag.after.empty() ? "" : " " + tag.after);
                const float beforeW = tag.before.empty() ? 0.0f : textWidth(tag.before, 12.0f) + 6.0f;
                const float afterW = tag.after.empty() ? 0.0f : textWidth(tag.after, 12.0f) + 6.0f;
                const float contentW = iconW > 0.0f ? beforeW + iconW + afterW : textWidth(words, 12.0f);
                const float w = std::min(196.0f, contentW + 16.0f);
                if (tx > x0 && tx + w > x0 + 200.0f) { tx = x0; ty -= 28.0f; }
                if (!unset) {
                    list->AddRectFilled(at(tx, ty + 13.0f), at(tx + w, ty - 13.0f), IM_COL32(250, 240, 210, a(255)), 6.0f * view.scale);
                    list->AddRect(at(tx, ty + 13.0f), at(tx + w, ty - 13.0f), ink, 6.0f * view.scale, 0, 2.0f * view.scale);
                } else {
                    for (float dx = 0.0f; dx < w; dx += 11.0f) {
                        list->AddLine(at(tx + dx, ty + 13.0f), at(tx + std::min(dx + 6.0f, w), ty + 13.0f), IM_COL32(110, 97, 82, a(255)), 1.5f * view.scale);
                        list->AddLine(at(tx + dx, ty - 13.0f), at(tx + std::min(dx + 6.0f, w), ty - 13.0f), IM_COL32(110, 97, 82, a(255)), 1.5f * view.scale);
                    }
                }
                if (iconW > 0.0f) {
                    // White Kenney art on its ink chip, the fade in alpha
                    // alone, with the gesture word beside it.
                    float x = tx + (w - contentW) / 2;
                    if (!tag.before.empty()) {
                        text(tag.before.c_str(), x, ty, 12.0f, 0x18120CFFu, 0);
                        x += beforeW;
                    }
                    DrawButtonIcon(list, at, view.scale, style, tag.token, x, ty, 22.0f, a(255));
                    if (!tag.after.empty()) text(tag.after.c_str(), x + iconW + 6.0f, ty, 12.0f, 0x18120CFFu, 0);
                } else {
                    text(words.c_str(), tx + w / 2, ty, fit(words, 12.0f, w - 8.0f), unset ? 0x6E6152FFu : 0x18120CFFu, 1);
                }
                tx += w + 7.0f;
            }
        }
    };
    drawCallouts(left, false);
    drawCallouts(right, true);

    // The bottom note (taped in Notebook, plain in Classic): motion, Tippi,
    // touch, quick menu and every live close route. No gyro row exists.
    // These stay sentences in text: the callouts above carry the icons, and
    // a sentence with a live binding in the middle reads better whole than
    // broken around a chip at this size.
    std::vector<std::string> lines;
    if (form == ControlsPadForm::SingleJoyCon) lines.push_back("A single Joy-Con is not supported.");
    lines.push_back("Shake: controller motion always works" +
                    (binds[7].empty() ? std::string("; buttons not set") : "; buttons " + labels(binds[7])));
    if (seen[6])
        lines.push_back("Tippi pointer: right stick aims" +
                        (binds[6].empty() ? std::string(", button not set") : ", " + labels(binds[6]) + " examines"));
#if SPM_PORT_UI
    lines.push_back(RuntimeConfigFile::TouchTippi(false) ? "Touch Tippi: drag to aim, let go to examine"
                                                          : "Touch Tippi: Off");
#endif
    if (!binds[4].empty() && !binds[5].empty())
        lines.push_back("Quick menu: " + labels(binds[5]) + " + " + labels(binds[4]));
    {
        const std::vector<std::string> routes = controls_model::CloseRoutes(binds);
        lines.push_back((binds[11].empty() ? std::string("Controls screen not set. Close: ") : std::string("Close: ")) +
                        (routes.empty() ? std::string("not set") : labels(routes, ", ")));
    }
    const float nTop = -98.0f, nBottom = -208.0f;
    const int firstVtx = list->VtxBuffer.Size;
    list->AddRectFilled(at(-344.0f, nTop - 6.0f), at(356.0f, nBottom - 6.0f), IM_COL32(0, 0, 0, a(60)), 6.0f * view.scale);
    list->AddRectFilled(at(-350.0f, nTop), at(350.0f, nBottom), notebook ? IM_COL32(255, 247, 200, a(255)) : IM_COL32(250, 240, 210, a(255)), 6.0f * view.scale);
    list->AddRect(at(-350.0f, nTop), at(350.0f, nBottom), ink, 6.0f * view.scale, 0, 2.2f * view.scale);
    if (notebook) list->AddLine(at(-350.0f, nTop - 20.0f), at(350.0f, nTop - 20.0f), IM_COL32(230, 120, 120, a(170)), 1.5f * view.scale);
    text("Also on your pad", -336.0f, nTop - 10.0f, 13.0f, notebook ? 0xDC3C28FFu : 0x18120CFFu, 0);
    const float step = lines.size() > 4 ? 16.5f : 19.0f;
    for (size_t i = 0; i < lines.size(); ++i)
        text(lines[i].c_str(), -336.0f, nTop - 34.0f - float(i) * step, fit(lines[i], 14.0f, 672.0f), 0x18120CFFu, 0);
    if (notebook) {
        // Turn the note 1.6 degrees about its centre, tape square on top.
        const ImVec2 c = at(0.0f, (nTop + nBottom) / 2.0f);
        const float ang = -1.6f * 3.14159265f / 180.0f, cs = std::cos(ang), sn = std::sin(ang);
        for (int i = firstVtx; i < list->VtxBuffer.Size; ++i) {
            ImVec2& v = list->VtxBuffer[i].pos;
            const float dx = v.x - c.x, dy = v.y - c.y;
            v = ImVec2(c.x + dx * cs + dy * sn, c.y - dx * sn + dy * cs);
        }
        list->AddRectFilled(at(-40.0f, nTop + 10.0f), at(40.0f, nTop - 8.0f), IM_COL32(255, 255, 255, a(140)));
    }
}

// New Super Paper Bros.: the boot screen "Hold the Wii Remote sideways." takes its line from a table in main.dol (one
// per language: the USA build has English, French and Japanese, the PAL build all five plus Japanese). Each one reads
// "Enjoy New Super Paper Bros!" instead, rewritten in guest memory once, by content, so it works for both regions;
// the controller in use is drawn on that screen by the button_icons texture sets.
void PatchBootStrings() {
    static bool done = false;
    if (done) return;
    done = true;
    static const char* const kLines[] = {
        "Hold the Wii Remote sideways.",
        "Hold the t\xe9l\xe9" "commande Wii sideways.",
        "Halte die Wii-Fernbedienung waagrecht.",
        "Tenez la t\xe9l\xe9" "commande Wii \xe0 l'horizontale.",
        "Sujeta el mando de Wii en posici\xf3n horizontal.",
        "Afferra il telecomando Wii alle estremit\xe0.",
        "\x82\x76\x82\x89\x82\x89\x83\x8a\x83\x82\x83\x52\x83\x93\x82\xf0\x81\x77\x82\xe6\x82\xb1\x82\xe0\x82\xbf\x81\x78"
        "\x82\xb5\x82\xc4\x82\xad\x82\xbe\x82\xb3\x82\xa2\x81\x42",  // Japanese, Shift-JIS
    };
    static constexpr std::string_view kText = "Enjoy New Super Paper Bros!";
    constexpr uint32_t kStart = 0x80004000u, kSize = 0x00600000u;  // main.dol's sections
    uint8_t* const mem = Memory::Contains(kStart, kSize) ? Memory::GetPointer(kStart, kSize) : nullptr;
    if (mem == nullptr) return;
    int patched = 0;
    for (const char* text : kLines) {
        const auto* line = reinterpret_cast<const uint8_t*>(text);  // bytes, not signed chars: the accented lines
        const size_t len = std::strlen(text) + 1;  // with its NUL: whole strings only
        for (uint8_t* p = mem; (p = std::search(p, mem + kSize, line, line + len)) != mem + kSize; p += len) {
            if (len - 1 < kText.size()) break;
            std::fill(p, p + len, uint8_t{0});
            std::copy(kText.begin(), kText.end(), p);
            ++patched;
        }
    }
    RT_LOGF(RT_TAG_RUNTIME, "boot screen: %d line(s) now read \"Enjoy New Super Paper Bros!\"\n", patched);
}

#if SPM_TOUCH_UI
// The same lines for a phone with no controller in use: it is shaken or tilted itself, SHAKE is a
// button on the glass, and a finger aims. Same length rule as the table's.
const char* TouchHint(const char* from) {
    static constexpr struct { const char* from; const char* to; } kHints[] = {
        {"Shake <icon PAD 0.65 1 1 8> up and down!", "Shake the phone, or hold SHAKE!"},
        {"Shake <icon PAD 0.65 1 1 8> with good timing!", "Shake it, or tap SHAKE, with good timing!"},
        {"Tilt <icon PAD 0.65 1 1 8> as shown!", "Tilt the phone as shown!"},
        {"Point the <icon PAD 0.65 1 1 8> at the screen!", "Drag on the screen to aim!"},
        {"Aim with your cursor and fire", "Drag to aim, let go to fire"},
        {"Shake <icon PAD 0.65 1 1 15> to wake up!", "Shake, or hold SHAKE, to wake up!"},
        {"Shake <icon PAD 0.65 1 1 15> to recover!", "Shake, or hold SHAKE, to recover!"},
        {"Shake <icon PAD 0.65 1 1 15> quickly to escape!", "Shake fast, or hold SHAKE, to escape!"},
        {"Hold the Wii Remote sideways.", "Hold the phone sideways."},
        {"Simply point your Wii Remote", "Simply point with a finger"},
    };
    for (const auto& hint : kHints)
        if (std::strcmp(hint.from, from) == 0) return hint.to;
    return nullptr;
}
bool TouchHintsInUse() { return aurora_button_icon_style() < 0; }
#endif

// The game's own instruction lines still talk about the Wii Remote: the Action Command prompts
// ("Shake <icon PAD ...> up and down!"), the status-recovery prompts, and a couple of prose lines.
// They live in the message files, which the game reads from the player's own game folder and keeps
// as text in guest memory, so the lines are rewritten there, by content, the same way
// PatchBootStrings does the boot screen. Each replacement is no longer than the line it replaces
// and the rest of the span is padded with spaces, never NULs: a message's text runs on into the
// file image behind it, so an early NUL could end the string for the game's parser, where
// trailing spaces are inert. The <icon PAD> pictogram goes with the wording: on the Switch there
// is no remote to shake or point, the controller is shaken (or the Shake action's buttons held,
// R/ZR at the defaults, which the pad layer turns into the same shake; the shake lines below
// compose their wording from the live bindings, so a rebinding is named correctly), and the
// pointer is aimed with the right stick. US lines only;
// other languages keep the original wording (their button pictograms are still swapped by the
// texture sets). PatchBootStrings claims the boot screen's own "Hold the Wii Remote sideways."
// first (it runs earlier in Draw), so the copy in this table is the message file's, the one the
// Flipside Arcade's instruction screens read.
// Message files load per area, not with the dol, so this cannot be a one-shot: it runs again
// whenever the game's sequence changes (a new area's file has been read by then). It used to
// also run every couple of seconds while lines were missing; on the Switch a pass over both
// memory ranges costs about a second and a half of game thread, which showed up as brutal
// launch hitching (stderr-24: 23 frames of ~1.51 s), so passes are sequence changes only.
void PatchMessageStrings() {
    struct Line {
        const char* from;
        const char* to;
        bool seen = false;
        // Shake lines only: the replacement is composed around the Shake action's live
        // binding labels (prefix + labels + suffix), so the wording names the buttons the
        // action currently answers to, the way the Controls panel resolves them. `to`
        // stays the default-bindings text, used when no pad style is applied, the labels
        // come out empty, or the composed line would outgrow the line it replaces.
        const char* prefix = nullptr;
        const char* suffix = nullptr;
    };
    static Line kLines[] = {
        {"Shake <icon PAD 0.65 1 1 8> up and down!", "Shake the controller, or hold R/ZR!", false,
         "Shake the controller, or hold ", "!"},
        {"Shake <icon PAD 0.65 1 1 8> with good timing!", "Shake, or hold R/ZR, with good timing!", false,
         "Shake, or hold ", ", with good timing!"},
        {"Tilt <icon PAD 0.65 1 1 8> as shown!", "Tilt the controller as shown!"},
        {"Point the <icon PAD 0.65 1 1 8> at the screen!", "Aim with the right stick!"},
        // The star and shell action commands ("Aim with your cursor and fire / at <icon>!"):
        // no cursor on the Switch, and the shot is WPAD A, the Flip button. The line shows
        // the game's own A-button icon tag (shortest attested form) instead of a typed
        // letter; the texture sets swap that icon to the Flip button's disc. First line
        // only, so the line break and the target icon keep their own bytes.
        {"Aim with your cursor and fire", "Press <icon PAD_A 0.6 0 0 2>"},
        {"Shake <icon PAD 0.65 1 1 15> to wake up!", "Shake it, or hold R/ZR, to wake up!", false,
         "Shake it, or hold ", ", to wake up!"},
        {"Shake <icon PAD 0.65 1 1 15> to recover!", "Shake it, or hold R/ZR, to recover!", false,
         "Shake it, or hold ", ", to recover!"},
        {"Shake <icon PAD 0.65 1 1 15> quickly to escape!", "Shake it fast, or hold R/ZR, to escape!", false,
         "Shake it fast, or hold ", ", to escape!"},
        {"Hold the Wii Remote sideways.", "Hold the controller sideways."},
        {"Simply point your Wii Remote", "Simply point your controller"},
    };
    // The Shake action's binding labels for the pad in use, "/" joined like the default
    // "R/ZR": the first two distinct bindings. Empty when no gamepad style is applied.
    const auto shakeLabels = []() -> std::string {
        const int style = aurora_button_icon_style();
        if (style < 0 || style >= 3) return "";
        const std::vector<std::string> names = GamepadBindingNames(style, 7); // the Shake action
        std::vector<std::string> distinct;
        for (const std::string& name : names) {
            const std::string label = GamepadBindingLabel(name, style);
            if (!label.empty() && std::find(distinct.begin(), distinct.end(), label) == distinct.end())
                distinct.push_back(label);
            if (distinct.size() >= 2) break;
        }
        std::string labels;
        for (const std::string& label : distinct) {
            if (!labels.empty()) labels += "/";
            labels += label;
        }
        return labels;
    };
    const std::string shakeLabelText = shakeLabels();
    static int lastSeq = -2;  // not a real sequence: the first Draw() call passes
    static int passes = 0;
    static bool allSeen = false;
    static bool gaveUp = false;  // the missing-lines log below has fired
    const int seq = SpmMapSweep::Seq();
    const bool seqChanged = seq != lastSeq;
    lastSeq = seq;
    if (!seqChanged) return;
    ++passes;
    // MEM1 holds the dol and the game's heaps, message buffers included. MEM2 is swept on
    // the first pass only, in case a build parks the buffers there: at 128 MB it is the
    // expensive half of a pass, and a line still missing after that pass is far more likely
    // not loaded yet than parked in MEM2.
    struct Range {
        uint32_t base;
        size_t size;
    };
    static constexpr Range kRanges[] = {{Memory::kMem1CachedBase, Memory::kMem1Size},
                                        {Memory::kMem2CachedBase, Memory::kMem2Size}};
    const size_t rangeCount = passes == 1 ? 2 : 1;
    int patched = 0;
    for (size_t r = 0; r < rangeCount; ++r) {
        const Range range = kRanges[r];
        uint8_t* const mem = Memory::Contains(range.base, range.size) ? Memory::GetPointer(range.base, range.size) : nullptr;
        if (mem == nullptr) continue;
        for (Line& line : kLines) {
            const auto* from = reinterpret_cast<const uint8_t*>(line.from);  // bytes, as in PatchBootStrings
            const size_t len = std::strlen(line.from);
            // The text written: composed around the live Shake labels for a shake line
            // when that fits the line it replaces, the table's own text otherwise.
            std::string composed;
            const char* to = line.to;
            if (line.prefix != nullptr && !shakeLabelText.empty()) {
                composed = std::string(line.prefix) + shakeLabelText + line.suffix;
                if (composed.size() <= len) to = composed.c_str();
            }
#if SPM_TOUCH_UI
            if (const char* hint = TouchHintsInUse() ? TouchHint(line.from) : nullptr) to = hint;
#endif
            const size_t toLen = std::strlen(to);
            if (toLen > len) continue;  // the table is length-checked by hand; never write long
            for (uint8_t* p = mem; (p = std::search(p, mem + range.size, from, from + len)) != mem + range.size; p += len) {
                if (p + len >= mem + range.size) break;
                // Whole lines only: the byte behind a match in the message file image is the
                // line's end (a newline, the next tag, or the NUL of a dol-resident copy).
                const uint8_t next = p[len];
                if (next != '\n' && next != '\r' && next != '\0' && next != '<') continue;
                std::copy(to, to + toLen, p);
                std::fill(p + toLen, p + len, uint8_t{' '});
                line.seen = true;
                ++patched;
            }
        }
    }
    allSeen = true;
    for (const Line& line : kLines) allSeen = allSeen && line.seen;
    if (patched > 0)
        RT_LOGF(RT_TAG_RUNTIME, "message strings: %d line(s) rewritten for the controller\n", patched);
    // A line can stay missing for a long while without anything being wrong (a line read
    // only by a late area, the Flipside Arcade's sideways copy for one, is not loaded until
    // that area is). After 40 passes the search logs how many lines never matched, once, so
    // a hardware log can tell a missing line apart from one that is just not loaded yet.
    if (!allSeen && !gaveUp && passes >= 40) {
        gaveUp = true;
        int missing = 0;
        for (const Line& line : kLines) missing += line.seen ? 0 : 1;
        RT_LOGF(RT_TAG_RUNTIME, "message strings: %d line(s) never found after %d passes\n", missing, passes);
    }
}

// ---- pmsmemo: the message-string patch memo (Switch Diagnostics "pmsmemo") ----
//
// Off in the runtime unless spm_pmsmemo_set turns it on; the Switch build does so by
// default (Diag::pmsMemo, pmsmemo=0 in dk_diag.txt turns it off), since the Nov 7 door
// test measured the search-every-pass patcher at one ~600-650 ms frame per door. Draw()
// runs PatchMessageStrings above whenever it is off, and that function is untouched. A pass of
// PatchMessageStrings costs a std::search of MEM1 (24 MiB) per line, and the Run-4 guest
// profile put it at 3.6% self on the game thread over a transit-heavy route: the lines
// and their addresses are stable pass to pass, so the searches mostly re-prove what the
// last pass already established. The memoised pass below remembers, per line, every
// occurrence a full search patched (address plus the exact span bytes written). On later
// passes each remembered occurrence is verified by content at its address: still holding
// the written span (or the span this pass would write, which differs only if the Shake
// bindings changed) means the patch is in place and no search runs for that line; holding
// the original line again means the area's file was re-read into the same buffer, and the
// patch is re-applied in place, exactly what the search would do at that occurrence.
// Anything else fails verification and the line falls back to the full original search,
// which rebuilds its memo. An address is never trusted without the content check, so a
// different string landing on a remembered address is caught and searched for properly.
// The memo is trusted in a range only where a search has covered that range and found
// the line in it: a line never found in a range keeps the full search there, because its
// first copy can load late (the arcade's sideways line is not loaded until its area is).
// Known boundary, stated plainly: a second simultaneously resident copy of a line
// appearing at a fresh address while every remembered copy still verifies would be
// missed until a remembered copy next fails verification; the game's message files are
// re-read per area into the same buffers, which is the pattern the in-place case covers.
// The verify-cheap / search-rare shape follows mkdd-nx's display-list cache design.

// [pmsmemo-core-begin]
struct PmsMemoEntry {
    uint32_t rangeBase = 0;
    size_t offset = 0;
    std::string written;  // the span bytes the patch wrote there (replacement + space padding)
};

struct PmsMemoStats {
    uint64_t verified = 0;      // remembered occurrences whose bytes still matched (search skipped)
    uint64_t inPlace = 0;       // remembered occurrences holding the original line again, re-patched in place
    uint64_t verifyFailed = 0;  // lines whose memo check failed and fell back to the full search
    uint64_t fullSearches = 0;  // full line searches run (lines searched; one sweep covers several)
    uint64_t sweeps = 0;        // passes over a whole range, each covering every line that needed a search
};

// One line of a message-string pass over one range: what it patches, and its memo.
struct PmsLineJob {
    const uint8_t* from = nullptr;
    size_t len = 0;
    const char* to = nullptr;
    size_t toLen = 0;
    std::string expected;  // the span a patch writes: the replacement, the rest of the line padded with spaces
    std::vector<PmsMemoEntry>* memo = nullptr;
    uint32_t* memoRanges = nullptr;
    bool* seen = nullptr;
};

// The memo half of a line: when a full search has covered this range and found the line,
// verify every remembered occurrence by content (re-patching in place one that holds the
// original line again). Returns true when the memo covered the line, so no search is
// needed; false sends the line to the sweep. Adds the occurrences it re-patched to patched.
bool PmsVerifyLine(uint8_t* mem, size_t rangeSize, uint32_t rangeBase, uint32_t rangeBit, PmsLineJob& job,
                   int& patched, PmsMemoStats& stats) {
    const size_t len = job.len;
    bool usable = (*job.memoRanges & rangeBit) != 0;
    if (usable) {
        usable = false;
        for (const PmsMemoEntry& e : *job.memo)
            if (e.rangeBase == rangeBase) {
                usable = true;
                break;
            }
    }
    if (!usable) return false;
    for (PmsMemoEntry& entry : *job.memo) {
        if (entry.rangeBase != rangeBase) continue;
        if (entry.offset + len >= rangeSize) {
            ++stats.verifyFailed;
            return false;
        }
        uint8_t* const p = mem + entry.offset;
        if (std::memcmp(p, entry.written.data(), len) == 0 || std::memcmp(p, job.expected.data(), len) == 0) {
            ++stats.verified;
            continue;
        }
        const uint8_t next = p[len];
        if (std::memcmp(p, job.from, len) == 0 && (next == '\n' || next == '\r' || next == '\0' || next == '<')) {
            // The area's file was read into the same buffer again: the original line
            // is back at the remembered address. Re-apply the patch in place,
            // exactly what the search would do at this occurrence.
            std::copy(job.to, job.to + job.toLen, p);
            std::fill(p + job.toLen, p + len, uint8_t{' '});
            entry.written = job.expected;
            ++stats.inPlace;
            ++patched;
            continue;
        }
        ++stats.verifyFailed;
        return false;
    }
    return true;
}

// The search half, for every line the memo did not cover, in one pass over the range
// instead of one std::search per line. The pass is a multi-pattern Horspool over the
// lines' first m bytes (m the shortest pending line): it looks at the last byte of each
// m-byte window, compares a line in full only where that byte can end one of the
// prefixes, and otherwise skips ahead by the shift table, which over MEM1's mostly binary
// contents is close to m bytes a step. The match rule is the search loop's in
// PatchMessageStrings: the whole line (followed by a newline, a NUL or a tag), the line
// ending before the range does, and scanning resumes after a patched span. The lines are
// distinct and none occurs inside another's replacement, so one interleaved pass patches
// exactly what the per-line searches would. Returns the occurrences patched.
int PmsSweep(uint8_t* mem, size_t rangeSize, uint32_t rangeBase, uint32_t rangeBit, PmsLineJob* const* jobs,
             size_t jobCount, PmsMemoStats& stats) {
    jobCount = std::min<size_t>(jobCount, 32);  // one bit per line below; the table has 10
    if (jobCount == 0) return 0;
    ++stats.sweeps;
    size_t m = jobs[0]->len;
    for (size_t i = 0; i < jobCount; ++i) m = std::min(m, jobs[i]->len);
    if (m == 0) return 0;
    std::array<uint32_t, 256> lastByte{};  // bit i: jobs[i]'s m-byte prefix ends with this byte
    std::array<size_t, 256> shift;
    shift.fill(m);
    for (size_t i = 0; i < jobCount; ++i) {
        PmsLineJob& job = *jobs[i];
        ++stats.fullSearches;
        job.memo->erase(std::remove_if(job.memo->begin(), job.memo->end(),
                                       [&](const PmsMemoEntry& e) { return e.rangeBase == rangeBase; }),
                        job.memo->end());
        *job.memoRanges |= rangeBit;
        lastByte[job.from[m - 1]] |= uint32_t{1} << i;
        for (size_t j = 0; j + 1 < m; ++j) shift[job.from[j]] = std::min(shift[job.from[j]], m - 1 - j);
    }
    int patched = 0;
    size_t pos = m - 1;  // the last byte of the window starting at pos - (m - 1)
    while (pos < rangeSize) {
        const uint8_t c = mem[pos];
        uint32_t candidates = lastByte[c];
        bool matched = false;
        while (candidates != 0) {
            const int i = __builtin_ctz(candidates);
            candidates &= candidates - 1;
            PmsLineJob& job = *jobs[i];
            const size_t len = job.len;
            uint8_t* const p = mem + (pos - (m - 1));
            if (static_cast<size_t>(mem + rangeSize - p) <= len) continue;  // a match must end before the range does
            if (std::memcmp(p, job.from, len) != 0) continue;
            const uint8_t next = p[len];
            if (next != '\n' && next != '\r' && next != '\0' && next != '<') continue;  // whole lines only
            std::copy(job.to, job.to + job.toLen, p);
            std::fill(p + job.toLen, p + len, uint8_t{' '});
            job.memo->push_back(PmsMemoEntry{rangeBase, static_cast<size_t>(p - mem), job.expected});
            *job.seen = true;
            ++patched;
            pos = static_cast<size_t>(p - mem) + len + (m - 1);  // resume after the patched span
            matched = true;
            break;
        }
        if (!matched) pos += shift[c];
    }
    return patched;
}
// [pmsmemo-core-end]

std::atomic<bool> g_pmsMemoOn{false};
PmsMemoStats g_pmsStats;

// The "pmsmemo" diag switch arrives through here (device.cpp's diag_init / diag_set), the
// same handshake as spm_pose_log_set / spm_rtt_log_set in spm_map_sweep.cpp.
extern "C" void spm_pmsmemo_set(bool enabled) { g_pmsMemoOn.store(enabled); }

// PatchMessageStrings with the address memo: the same pass structure, the same line
// table, the same per-pass scaffolding, with PmsPatchLine standing in for the bare
// search loop. Runs only while pmsmemo is on; the two variants keep separate statics, so
// flipping the switch mid-session just costs one full pass while the memo warms up.
void PatchMessageStringsMemoised() {
    struct Line {
        const char* from;
        const char* to;
        bool seen = false;
        const char* prefix = nullptr;
        const char* suffix = nullptr;
        std::vector<PmsMemoEntry> memo;
        uint32_t memoRanges = 0;  // bitmask over the pass's ranges a full search has covered
    };
    static Line kLines[] = {
        {"Shake <icon PAD 0.65 1 1 8> up and down!", "Shake the controller, or hold R/ZR!", false,
         "Shake the controller, or hold ", "!"},
        {"Shake <icon PAD 0.65 1 1 8> with good timing!", "Shake, or hold R/ZR, with good timing!", false,
         "Shake, or hold ", ", with good timing!"},
        {"Tilt <icon PAD 0.65 1 1 8> as shown!", "Tilt the controller as shown!"},
        {"Point the <icon PAD 0.65 1 1 8> at the screen!", "Aim with the right stick!"},
        {"Aim with your cursor and fire", "Press <icon PAD_A 0.6 0 0 2>"},
        {"Shake <icon PAD 0.65 1 1 15> to wake up!", "Shake it, or hold R/ZR, to wake up!", false,
         "Shake it, or hold ", ", to wake up!"},
        {"Shake <icon PAD 0.65 1 1 15> to recover!", "Shake it, or hold R/ZR, to recover!", false,
         "Shake it, or hold ", ", to recover!"},
        {"Shake <icon PAD 0.65 1 1 15> quickly to escape!", "Shake it fast, or hold R/ZR, to escape!", false,
         "Shake it fast, or hold ", ", to escape!"},
        {"Hold the Wii Remote sideways.", "Hold the controller sideways."},
        {"Simply point your Wii Remote", "Simply point your controller"},
    };
    const auto shakeLabels = []() -> std::string {
        const int style = aurora_button_icon_style();
        if (style < 0 || style >= 3) return "";
        const std::vector<std::string> names = GamepadBindingNames(style, 7); // the Shake action
        std::vector<std::string> distinct;
        for (const std::string& name : names) {
            const std::string label = GamepadBindingLabel(name, style);
            if (!label.empty() && std::find(distinct.begin(), distinct.end(), label) == distinct.end())
                distinct.push_back(label);
            if (distinct.size() >= 2) break;
        }
        std::string labels;
        for (const std::string& label : distinct) {
            if (!labels.empty()) labels += "/";
            labels += label;
        }
        return labels;
    };
    const std::string shakeLabelText = shakeLabels();
    static int lastSeq = -2;  // not a real sequence: the first Draw() call passes
    static int passes = 0;
    static bool allSeen = false;
    static bool gaveUp = false;  // the missing-lines log below has fired
    const int seq = SpmMapSweep::Seq();
    const bool seqChanged = seq != lastSeq;
    lastSeq = seq;
#if SPM_TOUCH_UI
    // A controller picked up or put down mid-room: the lines already written say the wrong thing,
    // so each remembered one still in place is written again in the other wording. No search.
    static bool s_touchHints = TouchHintsInUse();
    if (const bool touch = TouchHintsInUse(); touch != s_touchHints) {
        s_touchHints = touch;
        for (Line& line : kLines) {
            std::string text = line.to;
            const size_t len = std::strlen(line.from);
            if (touch) {
                if (const char* hint = TouchHint(line.from)) text = hint;
            } else if (line.prefix != nullptr && !shakeLabelText.empty() &&
                       std::strlen(line.prefix) + shakeLabelText.size() + std::strlen(line.suffix) <= len) {
                text = std::string(line.prefix) + shakeLabelText + line.suffix;
            }
            if (text.size() > len) continue;
            text.append(len - text.size(), ' ');
            for (PmsMemoEntry& entry : line.memo) {
                const uint32_t at = entry.rangeBase + static_cast<uint32_t>(entry.offset);
                uint8_t* const p = Memory::Contains(at, len) ? Memory::GetPointer(at, len) : nullptr;
                if (p == nullptr || entry.written.size() != len || std::memcmp(p, entry.written.data(), len) != 0) continue;
                std::memcpy(p, text.data(), len);
                entry.written = text;
            }
        }
    }
#endif
    if (!seqChanged) return;
    ++passes;
    struct Range {
        uint32_t base;
        size_t size;
    };
    static constexpr Range kRanges[] = {{Memory::kMem1CachedBase, Memory::kMem1Size},
                                        {Memory::kMem2CachedBase, Memory::kMem2Size}};
    const size_t rangeCount = passes == 1 ? 2 : 1;
    int patched = 0;
    for (size_t r = 0; r < rangeCount; ++r) {
        const Range range = kRanges[r];
        uint8_t* const mem = Memory::Contains(range.base, range.size) ? Memory::GetPointer(range.base, range.size) : nullptr;
        if (mem == nullptr) continue;
        const uint32_t rangeBit = uint32_t{1} << r;
        constexpr size_t kLineCount = std::size(kLines);
        std::array<std::string, kLineCount> composed;
        std::array<PmsLineJob, kLineCount> jobs;
        std::array<PmsLineJob*, kLineCount> pending{};
        size_t pendingCount = 0;
        for (size_t i = 0; i < kLineCount; ++i) {
            Line& line = kLines[i];
            PmsLineJob& job = jobs[i];
            job.from = reinterpret_cast<const uint8_t*>(line.from);  // bytes, as in PatchBootStrings
            job.len = std::strlen(line.from);
            job.to = line.to;
            if (line.prefix != nullptr && !shakeLabelText.empty()) {
                composed[i] = std::string(line.prefix) + shakeLabelText + line.suffix;
                if (composed[i].size() <= job.len) job.to = composed[i].c_str();
            }
#if SPM_TOUCH_UI
            if (const char* hint = TouchHintsInUse() ? TouchHint(line.from) : nullptr) job.to = hint;
#endif
            job.toLen = std::strlen(job.to);
            if (job.toLen > job.len) continue;  // the table is length-checked by hand; never write long
            job.expected.assign(job.to, job.toLen);
            job.expected.append(job.len - job.toLen, ' ');
            job.memo = &line.memo;
            job.memoRanges = &line.memoRanges;
            job.seen = &line.seen;
            if (!PmsVerifyLine(mem, range.size, range.base, rangeBit, job, patched, g_pmsStats))
                pending[pendingCount++] = &job;
        }
        // Every line the memo did not cover, in one pass over the range.
        patched += PmsSweep(mem, range.size, range.base, rangeBit, pending.data(), pendingCount, g_pmsStats);
    }
    allSeen = true;
    for (const Line& line : kLines) allSeen = allSeen && line.seen;
    if (patched > 0)
        RT_LOGF(RT_TAG_RUNTIME, "message strings: %d line(s) rewritten for the controller\n", patched);
    RT_LOGF(RT_TAG_RUNTIME,
            "[pmsmemo] pass %d: %llu verified, %llu re-patched in place, %llu verify failures, %llu full searches in %llu sweeps (cumulative)\n",
            passes, static_cast<unsigned long long>(g_pmsStats.verified),
            static_cast<unsigned long long>(g_pmsStats.inPlace),
            static_cast<unsigned long long>(g_pmsStats.verifyFailed),
            static_cast<unsigned long long>(g_pmsStats.fullSearches),
            static_cast<unsigned long long>(g_pmsStats.sweeps));
    if (!allSeen && !gaveUp && passes >= 40) {
        gaveUp = true;
        int missing = 0;
        for (const Line& line : kLines) missing += line.seen ? 0 : 1;
        RT_LOGF(RT_TAG_RUNTIME, "message strings: %d line(s) never found after %d passes\n", missing, passes);
    }
}

// ---- Options: the player's settings menu, drawn like the game's own menus (its font, a paper card) ----
// Opened with HOME / F10 / a controller's Guide button; the game is frozen while it is up. The ImGui panel above is
// for development only (Options > Game > Developer tools).
namespace {

void SetFrameInterpolationMode(int mode) {
    g_frameInterpolationMode = mode;
    const uint32_t targetFps = kFrameInterpolationTargetFps[static_cast<size_t>(mode)];
    aurora_set_frame_interpolation_fps(targetFps);
    RuntimeConfigFile::SetFrameInterpolationFps(targetFps);
    LimitResolutionForFrameRate();
    if (aurora_get_display_mode() == AURORA_DISPLAY_MODE_EXCLUSIVE) aurora_set_display_mode(AURORA_DISPLAY_MODE_EXCLUSIVE);
}

void UpdateGameSpeed() {
    uint32_t speed = 1;
    if (!g_optOpen && !g_radialOpen && !StartupScreenVisible() && g_fasterMenus) {
        const int seq = SpmMapSweep::Seq();
        if (seq == 3 || seq == 5 || SpmMapSweep::PauseMenuOpen()) speed = 2;  // map changes, file load, pause menu
    }
    if (speed == g_appliedSpeed) return;
    // Faster than the display: presents must not wait for it, and interpolated frames would only slow it down.
    const bool fast = speed > 1;
    if (fast != (g_appliedSpeed > 1)) {
        aurora_set_vsync(fast ? false : g_vsync.load());
        aurora_set_frame_interpolation_fps(fast ? 0 : kFrameInterpolationTargetFps[static_cast<size_t>(g_frameInterpolationMode)]);
    }
    VI_HLE_SetSpeed(speed);
    g_appliedSpeed = speed;
}

// Controller rows of Options > Controls: the GameCube-style button each Wii Remote button comes from (virtual_remote.cpp
// PadIntent turns them into the sideways remote).
struct PadRow { const char* label; uint16_t target; };
constexpr PadRow kPadRows[] = {
    {"Jump (2)", PAD_BUTTON_A}, {"Pixl (1)", PAD_BUTTON_B}, {"Flip / Ability (A)", PAD_BUTTON_Y},
    {"Pause menu (+)", PAD_BUTTON_START}, {"Minus (-)", PAD_TRIGGER_L}, {"Shake", PAD_TRIGGER_Z},
};
Clock::time_point g_optCaptureEnd{};

std::string PadBindingLabel(uint16_t target) {
    uint32_t count = 0;
    const auto* maps = PADGetButtonMappings(static_cast<uint32_t>(g_controllerPort), &count);
    for (uint32_t i = 0; maps && i < count; ++i)
        if (maps[i].padButton == target) return NativeButtonForValue(maps[i].nativeButton).label;
    return "Unmapped";
}

// The key or controller button being picked for a Controls row: polled every frame until it is pressed.
void PollOptionsCapture() {
    if (Keybinds::Capturing() >= 0 && Keybinds::PollCapture()) g_optCaptureEnd = Clock::now();
    if (g_optPadCapture < 0 && g_optGamepadCapture < 0) return;
    if (!g_rebind.active) {
        g_optPadCapture = -1;
        g_optGamepadCapture = -1;
        g_optCaptureEnd = Clock::now();
        return;
    }
    auto* pad = SDL_GetGamepadFromID(g_rebind.instance);
    if (!pad || Clock::now() > g_rebind.deadline) {
        g_rebind.active = false;
        return;
    }
    for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT && g_rebind.active; ++i) {
        const bool down = SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(i));
        if (down && !g_rebind.buttons[i]) CompleteRebind(static_cast<uint32_t>(i));
        g_rebind.buttons[i] = down;
    }
    for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT && g_rebind.active; ++i) {
        const int value = SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(i));
        if (std::abs(value) < 8000) g_rebind.axesReady[i] = true;
        if (g_rebind.axesReady[i] && std::abs(value) >= 16384) CompleteRebind(PADEncodeAxisButton(i, value < 0));
    }
}

bool OptionsCapturing() {
    return Keybinds::Capturing() >= 0 || g_optPadCapture >= 0 || g_optGamepadCapture >= 0 ||
           Clock::now() - g_optCaptureEnd < std::chrono::milliseconds(400);
}

void SetOptionsOpen(bool open) {
    if (open == g_optOpen || (open && g_radialOpen)) return;  // one freeze, one menu
    g_optOpen = open;
    g_optLastToggle = Clock::now();
    g_optQuitPrompt = false;
    g_optResetPrompt = false;
#if SPM_PORT_UI
    if (!open && g_clearCacheState == 1) g_clearCacheState = 0;  // closing cancels a pending clear
#endif
    if (open) {
        g_optOpenedAt = Clock::now();
        g_optRow = 0;
    }
    SpmMapSweep::SetGamePaused(open);
}

void RequestOptionsToggle() {
    if (StartupScreenVisible() || g_radialOpen || g_radialPending ||
        Clock::now() - g_optLastToggle < std::chrono::milliseconds(250))
        return;
    g_optToggleRequest = true;
}

struct OptRow {
    std::string label;
    std::string value;             // empty: an action row
    std::function<void(int)> step; // -1 / +1 for a value, 0 for confirm
    // Owned text, so a builder may compose it per state (the Update row's
    // help carries the updater state); literals still convert implicitly.
    std::string help;
    // A section heading (the Controls page's Movement / Actions / System
    // groups): drawn as a title, never selectable. Navigation skips these
    // rows and the draw never puts the selection box on one, so step is
    // never called; it still gets a no-op step so an accidental call is safe.
    bool heading = false;
    // A two-cell table row (the Switch Controls page's gamepad bindings):
    // value is the first slot's cell, value2 the second slot's. Left and
    // right move the cell focus (g_optGamepadCol) instead of stepping a
    // value, and confirm starts a capture for the focused cell only. Only
    // the gamepad builder sets this, so no other page changes shape.
    bool cells = false;
    std::string value2;
    std::string value3;  // only where a third input exists
    int cellCount = 2;
    // A binding cell's live input token and the note that must survive its
    // Kenney icon (a conflict, hand-edited extras), plus the pad style the
    // tokens belong to. The value strings stay the whole text, so a token
    // with no art, a missing icons folder, not set and a capture all draw
    // exactly what they drew before. An empty token is never an icon.
    std::string cellTokens[3];
    std::string cellNotes[3];
    int cellStyle = 2;
    // The value only says how things stand and pressing the row is all it does (Prepare
    // graphics): the touch menu draws no arrows on it.
    bool press = false;
};

// A section heading row, for OptionsRows builders: the draw renders it as a
// title and navigation skips it (see OptRow::heading). Pages whose row lists
// are shared with the PC build add these under __SWITCH__ only, so the PC
// pages keep their exact upstream shape.
OptRow SectionHeading(const char* label) {
    OptRow row;
    row.label = label;
    row.heading = true;
    row.step = [](int) {};
    return row;
}

std::string OnOff(bool on) { return on ? "On" : "Off"; }
std::string Percent(int v) { return std::to_string(v) + "%"; }
int Cycle(int v, int dir, int count) { return ((v + dir) % count + count) % count; }

void StepVolume(int& percent, int dir, void (*apply)(float), bool (*save)(float)) {
    percent = std::clamp(percent + (dir == 0 ? 10 : dir * 10), 0, 100);
    if (dir == 0 && percent == 100) percent = 0;
    apply(percent / 100.0f);
    save(percent / 100.0f);
}

constexpr const char* kOptTabs[] = {
    "Game", "Display", "Sound", "Controls", "Cheats", "Mods",
#if SPM_PORT_UI
    "Developer", "Diagnostics",  // this port's own pages: the retired Developer shell's rows
#endif
};
constexpr int kOptTabCount = int(std::size(kOptTabs));

#if SPM_PORT_UI
// The dk_diag.txt switches the Diagnostics page carries, in page order: key, row label, the
// heading the switch starts in dk_diag.txt (null to stay under the one above), and help text.
// One table, so a key cannot lose its label or help text the way three parallel lists could.
struct DiagRow {
    const char* key;
    const char* label;
    const char* group;
    const char* help;
};
#if SPM_TOUCH_UI
// A phone's set (spm_port_diag.cpp): the shared runtime's and Aurora's switches, without the
// deko3d renderer's. Kept in spm_diag.txt.
constexpr DiagRow kDiagRows[] = {
    {"nomerge", "No draw merging (nomerge)", "Rendering checks",
     "Stops Aurora merging compatible draws. Slower, but isolates bugs caused by merging."},
    {"arrayup", "Re-upload vertex arrays (arrayup)", nullptr,
     "Re-uploads every draw's vertex arrays instead of using Aurora's cached copies. Slower; tests for stale vertex data."},
    {"wiisuppress", "Hide the tutorial's Wii Remote (wiisuppress)", nullptr,
     "On by default. Skips the Wii Remote model the tutorials wave about, so only the prompt is left."},
    {"wings", "Actors wait off screen (wings)", nullptr,
     "On by default. In story scenes, whoever waits just past the edge of the game's own picture waits past the edge of yours. Turn it off if someone goes missing at the side."},
    {"uvlog", "UV trace (uvlog)", "Logs",
     "Logs staged textures whose coordinate scale and size disagree. For textures that sample the wrong place."},
    {"mtxlog", "Matrix trace (mtxlog)", nullptr,
     "Logs the texture matrices staged for each draw. For textures transformed wrongly; the log can get large."},
    {"poselog", "Anim pose log (poselog)", nullptr,
     "Logs each Wii Remote teaching pose drawn once, with its map and sequence. Changes nothing on screen."},
    {"rttlog", "Return to title log (rttlog)", nullptr,
     "While the game loads, logs once a second what the file select is waiting for. Changes nothing."},
    {"perftimer", "Performance timers (perftimer)", "Performance",
     "Every 600 frames, logs producer, map-wait, encode, decode and total frame times, to show where frame time goes."},
    {"pmsmemo", "Message-string memo (pmsmemo)", nullptr,
     "On by default. Rewrites the control hints from remembered addresses instead of searching all of the game's memory at each area change, which removes a hitch at doors."},
    {"hitindex", "Name lookup index (hitindex)", nullptr,
     "On by default. Answers the game's lookups of map pieces by name from an index instead of a scan."},
    {"applymemo", "Display-list memo (applymemo)", nullptr,
     "On by default. Skips setting up vertex state again when a display list arrives unchanged. Turn it off if anything draws wrong."},
    {"sealdefer", "Deferred present seal (sealdefer)", nullptr,
     "On by default. Finishes a frame's hand-over off the game's own thread. Does nothing while the GX worker is off."},
    {"vcache", "Decoded-list vertex cache (vcache)", nullptr,
     "Experiment: when the same display list arrives under the same GX state, replays what it decoded to instead of decoding it again. Turn it off if anything draws wrong."},
    {"dlprobe", "Display-list cache probe (dlprobe)", nullptr,
     "Measurement only: hashes every display list and logs how much came back unchanged. Slower while on."},
    {"reverboff", "Reverb off (reverboff)", nullptr,
     "Measurement only: skips the game's reverb, so sound is drier. Compare frame times with it off."},
    {"godmode", "God mode (godmode)", "Test helpers",
     "For test runs: HP stays full from the start, and stays on. Separate from the Cheats page's Infinite HP."},
    {"cpthread", "GX decode thread (cpthread)", "Threads",
     "Decodes the game's graphics commands on a second core. On in the Switch version; off here until it has been tried on a phone. Turn it off if anything draws wrong."},
    {"gxworker", "GX call records (gxworker)", nullptr, ""},
    {"gxdefer", "Deferred GX records (gxdefer)", nullptr, ""},
    {"gxthread", "GX worker thread (gxthread)", nullptr, ""},
};
#else
constexpr DiagRow kDiagRows[] = {
    {"depth_off", "Depth test off (depth_off)", "Rendering checks",
     "Turns depth and stencil tests off everywhere, so geometry shows through. For isolating depth bugs."},
    {"cull_off", "Face culling off (cull_off)", nullptr,
     "Turns back-face culling off, so hidden faces are drawn. For geometry that vanishes."},
    {"magenta", "Magenta behind the picture (magenta)", nullptr,
     "Clears the screen magenta before the picture is copied on. Any magenta left is a pixel the copy missed."},
    {"efbclear", "Clear the EFB each pass (efbclear)", nullptr,
     "Clears colour to magenta on EFB passes with a depth target. Magenta on screen means those passes reach the picture."},
    {"nomerge", "No draw merging (nomerge)", nullptr,
     "Stops Aurora merging compatible draws. Slower, but isolates bugs caused by merging."},
    {"arrayup", "Re-upload vertex arrays (arrayup)", nullptr,
     "Re-uploads every draw's vertex arrays instead of using Aurora's cached copies. Slower; tests for stale vertex data."},
    {"picdump", "Log frame brightness (picdump)", "Dumps and traces",
     "At a few presents, logs the picture's brightness: quadrant averages and the centre pixel. Saves no image."},
    {"bufdump", "Log staged buffers (bufdump)", nullptr,
     "At presents 600, 1800 and 3600, logs each live buffer's size, usage and non-zero words. Can hitch."},
    {"texdump", "Dump textures (texdump)", nullptr,
     "At a few presents, saves the most-sampled textures and their mip levels to UserData/Logs."},
    {"shaderdump", "Dump shaders (shaderdump)", nullptr,
     "Saves each new shader's WGSL and GLSL side by side under its cache key."},
    {"uvlog", "UV trace (uvlog)", nullptr,
     "Logs staged textures whose coordinate scale and size disagree. For textures that sample the wrong place."},
    {"mtxlog", "Matrix trace (mtxlog)", nullptr,
     "Logs the texture matrices staged for each draw. For textures transformed wrongly; the log can get large."},
    {"poselog", "Anim pose log (poselog)", nullptr,
     "Logs each Wii Remote teaching pose drawn (n_controler archive, group and pose) once, with its map and sequence. Changes nothing on screen."},
    {"perftimer", "Performance timers (perftimer)", "Performance",
     "Every 600 frames, logs producer, map-wait, encode, decode and total frame times, to show where frame time goes."},
    {"profile", "Guest profiler (profile)", nullptr,
     "Samples the game, GX decode and GX worker threads 200 times a second. Turning it off logs the hottest guest functions and stacks."},
    {"pmsmemo", "Message-string memo (pmsmemo)", nullptr,
     "On by default. Rewrites the controller hint text from remembered addresses instead of searching all of MEM1 at each area change, which removes a 600 ms hitch at doors."},
    {"fps30", "30 fps cap (fps30)", nullptr,
     "Caps gameplay at 30 fps, each frame held for two refreshes, while the game keeps its own pace. The title screen and Prepare graphics are not capped."},
    {"gxskip", "GX suppression spike (gxskip)", nullptr,
     "Measurement only: throws away every second gameplay frame's GX output, and the [gxskip] line prices a tick with no GX work. Expect judder; turn it off to play."},
    {"dlprobe", "Display-list cache probe (dlprobe)", nullptr,
     "Measurement only: hashes every display list, and the [dlprobe] line says how much came back unchanged. Caches nothing; submitting lists is slower while on."},
    {"reverboff", "Reverb off (reverboff)", nullptr,
     "Measurement only: skips the game's reverb (about a tenth of the frame at stock), so sound is drier. Compare frame times with it off."},
    {"clockfloor", "Clock floor (clockfloor)", nullptr,
     "Handheld: about once a second, raises any clock below stock (1020 MHz CPU, 384 MHz GPU, 1331 MHz memory) back to stock. Never goes above stock, and does nothing docked."},
    {"axfxnative", "AXFX Hi reverb native (axfxnative)", nullptr,
     "Does nothing in this build. Reserved for running the game's reverb callback as native code, which needs a mechanism not built yet. Leave it off."},
    {"gxdedup", "GX setter dedup (gxdedup)", nullptr,
     "Experiment: vertex state setters skip re-sending a value GX already holds (never while a display list records), counted in the [gxdedup] line. Turn it off if anything draws wrong."},
    {"dstep", "Double-step full speed (dstep)", nullptr,
     "For heavy rooms: two game ticks per picture, the first not drawn, so the game can run up to twice the picture's rate. The [dstep] line shows what it reached; the 30 fps cap stands down."},
    {"dflushcoal", "DCFlush drain coalescing (dflushcoal)", nullptr,
     "Experiment: a data cache flush skips its wait for the GX worker when an earlier flush this frame already waited and nothing was recorded since. Turn it off if anything draws wrong."},
    {"dcnosync", "DCFlush without waiting (dcnosync)", nullptr,
     "On by default. A data cache flush marks the caches over that memory as changed instead of waiting for the GX worker; flushes over a screen copy still wait. Turn it off if doors, flips or textures look wrong."},
    {"invtexq", "Queue texture invalidates (invtexq)", nullptr,
     "On by default. Queues texture cache invalidations for the GX worker instead of waiting for it. Turn it off if a texture looks stale."},
    {"kpadnosync", "Controller read without waiting (kpadnosync)", nullptr,
     "Experiment: the once-a-frame controller read stops waiting for the GX worker to finish the frame. Turn it off if controls or the picture seem off."},
    {"natnosync", "Non-graphics calls without waiting (natnosync)", nullptr,
     "On by default. The game's calls into the port outside graphics (pad, timers, sound, saves and the like) stop waiting for the GX worker; this covers kpadnosync too. Turn it off if anything seems off."},
    {"gxspin", "GX worker short poll (gxspin)", nullptr,
     "On by default. A caught-up GX worker looks for new work for about a millisecond before it sleeps, so the game rarely has to wake it."},
    {"vcache", "Decoded-list vertex cache (vcache)", nullptr,
     "Experiment: when the same display list arrives under the same GX state, replays what it decoded to instead of decoding it again, counted in the [vcache] line. Turn it off if anything draws wrong."},
    {"godmode", "God mode (godmode)", "Test helpers",
     "For test runs: HP stays full from boot, saved in dk_diag.txt. Separate from the Cheats page's Infinite HP."},
    {"cpthread", "GX decode thread (cpthread)", "Threads",
     "Decodes GX commands on core 1 instead of the game thread. On by default; switches at the end of the frame. Turn it off if anything draws wrong."},
    {"gxworker", "GX call records (gxworker)", nullptr,
     "Records GX calls and replays each at once, from the next frame. Anything that looks different is a call records don't carry yet."},
    {"gxdefer", "Deferred GX records (gxdefer)", nullptr,
     "Like GX call records, but replay waits until the game next needs GX state back. Turns records on. Turn it off if anything draws wrong."},
    {"gxthread", "GX worker thread (gxthread)", nullptr,
     "Like deferred records, but replay runs on its own thread on core 2. Turns records on. Experimental; turn it off if anything draws wrong or stalls."},
    {"dkcmd", "Command channel (dkcmd)", "Command channel",
     "Reads UserData/dk_cmd.txt twice a second and runs the command in it (flush, mark or set a switch). For scripted test runs."},
};
#endif
constexpr int kDiagCount = int(std::size(kDiagRows));

// One switch's line in dk_diag.txt: "key=0" or "key=1", padded so the row's name sits in a
// comment at a fixed column. device.cpp's diag_init reads the file back. The layout also stays
// readable by builds from before comments were allowed: those took a line naming a key, with
// "=0" for off, so every line keeps "key=N" unspaced and no comment ever names a key.
std::string FormatDiagLine(const DiagRow& row) {
    constexpr int kCommentColumn = 16;
    const char* nameEnd = std::strstr(row.label, " (");
    const int nameLength = nameEnd ? int(nameEnd - row.label) : int(std::strlen(row.label));
    const int used = int(std::strlen(row.key)) + 2;
    char buffer[256];
    std::snprintf(buffer, sizeof(buffer), "%s=%d%*s# %.*s\n", row.key, swdk::diag_get(row.key) ? 1 : 0,
                  used < kCommentColumn ? kCommentColumn - used : 1, "", nameLength, row.label);
    return buffer;
}

// Persists the switches after a Diagnostics flip. A hand-edited dk_diag.txt is the player's
// file, not the menu's scratchpad: the old writer truncated it and regenerated the whole
// template, silently deleting hand comments, the player's own ordering, and any key this
// build does not know (a newer build's switch vanished the first time an older build's menu
// flipped anything). Now the existing file is read and only the lines this page owns change:
// a known key's line is rewritten in place with the live value, in the file's own position;
// every other line (comments, blank lines, unknown keys) is carried through untouched; known
// keys the file lacks are appended at the end. Only a missing or empty file gets the full
// generated template, grouped under the table's headings.
void WriteDiagFileBack() {
#if SPM_TOUCH_UI
    const std::string path = swdk::diag_path();
    const char* const kPath = path.c_str();
#else
    constexpr const char* kPath = "/switch/spm-nx/UserData/dk_diag.txt";
#endif
    std::string existing;
    if (FILE* in = std::fopen(kPath, "rb")) {
        char chunk[4096];
        size_t got;
        while ((got = std::fread(chunk, 1, sizeof(chunk), in)) > 0) existing.append(chunk, got);
        std::fclose(in);
    }

    std::string out;
    if (existing.empty()) {
        out = "# spm-nx diagnostic switches: 1 turns one on, 0 turns it off.\n"
              "# Read at launch. The Diagnostics page in the settings menu changes them while the\n"
              "# game runs and writes them back here, keeping your own comments, ordering, and\n"
              "# any keys it does not know.\n";
        for (const DiagRow& row : kDiagRows) {
            if (row.group != nullptr) {
                out += "\n# ";
                out += row.group;
                out += "\n";
            }
            out += FormatDiagLine(row);
        }
    } else {
        bool written[kDiagCount] = {};
        size_t pos = 0;
        while (pos < existing.size()) {
            const size_t eol = existing.find('\n', pos);
            const size_t len = eol == std::string::npos ? existing.size() - pos : eol - pos + 1;
            const std::string line = existing.substr(pos, len);
            pos += len;
            // A line this page owns: optional leading spaces, one of the table's keys, optional
            // spaces, then '='. Anything else is the player's and passes through as written.
            int owned = -1;
            {
                size_t i = line.find_first_not_of(" \t");
                if (i != std::string::npos) {
                    const size_t j = line.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_", i);
                    const std::string key = line.substr(i, (j == std::string::npos ? line.size() : j) - i);
                    size_t k = j == std::string::npos ? line.size() : j;
                    while (k < line.size() && (line[k] == ' ' || line[k] == '\t')) ++k;
                    if (k < line.size() && line[k] == '=')
                        for (int n = 0; n < kDiagCount; ++n)
                            if (key == kDiagRows[n].key) owned = n;
                }
            }
            // Every owned line is rewritten, duplicates included: the boot parser reads
            // the file in order and the last line naming a key wins, so carrying a stale
            // duplicate through unchanged would let it override the value written here
            // at the next boot. written[] now only tracks which keys the file has at
            // all, for the append-missing pass below.
            if (owned >= 0) {
                out += FormatDiagLine(kDiagRows[owned]);
                written[owned] = true;
            } else {
                out += line;
            }
        }
        bool appended = false;
        for (int n = 0; n < kDiagCount; ++n) {
            if (written[n]) continue;
            if (!appended) {
                if (out.empty() || out.back() != '\n') out += "\n";
                out += "\n# Added by the Diagnostics page\n";
                appended = true;
            }
            out += FormatDiagLine(kDiagRows[n]);
        }
    }

    FILE* file = std::fopen(kPath, "w");
    if (file == nullptr) {
        std::fprintf(stderr, "[diag] menu: could not write back %s\n", kPath);
        return;
    }
    std::fwrite(out.data(), 1, out.size(), file);
    std::fclose(file);
}

void SetDiagKey(int n, bool on) {
    const char* key = kDiagRows[n].key;
    if (!swdk::diag_set(key, on)) return;
    // diag_cmd_poll's marker format (device.cpp): diag_set does not log, so
    // the menu emits the marker itself, then persists the file like the file
    // had been edited by hand.
    std::fprintf(stderr, "[diag] set %s=%s at present %llu\n", key, on ? "1" : "0",
                 static_cast<unsigned long long>(swdk::diag_present_count()));
    swdk::log_flush();
    WriteDiagFileBack();
}

void SetDiagKeyByKey(const char* key, bool on) {
    for (int n = 0; n < kDiagCount; ++n)
        if (std::strcmp(kDiagRows[n].key, key) == 0) {
            SetDiagKey(n, on);
            return;
        }
}

// The mode ladder itself, for the Diagnostics page's one GX row: 0 off, 1 records, 2 deferred,
// 3 threaded (device.cpp's apply_gx_worker_mode reads gxthread over gxdefer over gxworker).
int GxWorkerMode() {
    return swdk::diag_get("gxthread") ? 3 : swdk::diag_get("gxdefer") ? 2 : swdk::diag_get("gxworker") ? 1 : 0;
}

// Picking a rung writes the three keys the way the ladder reads them: exactly the rung's key
// on, the other two off. Three independent toggles (the old page) let the file say
// gxthread=1, gxdefer=0, gxworker=0 for a working threaded setup, which reads as broken, and
// made flipping a weaker switch under a stronger one a visible no-op. Only keys that change
// are flipped, so moving one rung costs one write-back, not three.
void SetGxWorkerMode(int mode) {
    const struct { const char* key; bool on; } want[] = {
        {"gxworker", mode == 1}, {"gxdefer", mode == 2}, {"gxthread", mode == 3}};
    for (const auto& w : want)
        if (swdk::diag_get(w.key) != w.on) SetDiagKeyByKey(w.key, w.on);
}
#endif

// Reset all settings (the Game page's row, behind its confirm prompt): every setting this
// menu owns goes back to the value a fresh install boots with, through the same setters
// and helpers the rows themselves use, so live state and Config.toml agree afterwards.
// Game, display, sound, the session cheats, controller bindings for every style, and (on
// Switch) the Developer page's values and the Diagnostics switches, whose defaults are
// the Diag field initialisers; WriteDiagFileBack then persists them like any page flip.
// Saves, mods and the shader cache are not settings and are not touched. Some display
// values (aspect, texture replacements) only take effect at the next launch, exactly as
// when their own rows change them.
void ResetAllSettings() {
    // Game.
    g_fasterMenus = true;
    RuntimeConfigFile::SetFasterMenus(true);
    g_saveAnywhere = true;
    RuntimeConfigFile::SetSaveAnywhere(true);
    g_stickClickRadial = kRadialByDefault;
    RuntimeConfigFile::SetStickClickRadial(kRadialByDefault);
#if SPM_REGION_PAL
    RuntimeConfigFile::SetLanguage("en");
#endif
    // Display. The resolution default is the one g_resolutionScale initialises with.
#if SPM_PORT_UI
    SetResolutionScale(1.5f);
#else
    SetResolutionScale(1.0f);
#endif
#if defined(__SWITCH__)
    // 16:9 is what a fresh Switch install seeds, and Fill Window is the one
    // value the Switch aspect row steps past, so resetting to it left a label
    // the player could not cycle back to.
    SetAspectMode(DisplaySettings::kAspect16x9);
#else
    SetAspectMode(DisplaySettings::kAspectFill);
#endif
    SetShowFps(false);
#if SPM_PORT_UI
    RuntimeConfigFile::Mutable().textureReplacements = true;
    RuntimeConfigFile::WriteSetting("video", "texture_replacements", "true");
#else
    SetVSync(true);
#endif
#if !defined(__SWITCH__)
    SetFrameInterpolationMode(0);
#endif
    // Sound.
    g_audioVolumePercent = 100;
    AudioBackend::Instance().SetMasterVolume(1.0f);
    RuntimeConfigFile::SetAudioVolume(1.0f);
    g_musicVolumePercent = 100;
    MusicAttenuation::SetMusicVolume(1.0f);
    RuntimeConfigFile::SetMusicVolume(1.0f);
    g_soundEffectsVolumePercent = 100;
    MusicAttenuation::SetSoundEffectsVolume(1.0f);
    RuntimeConfigFile::SetSoundEffectsVolume(1.0f);
    g_voicesVolumePercent = 100;
    MusicAttenuation::SetVoicesVolume(1.0f);
    RuntimeConfigFile::SetVoicesVolume(1.0f);
    MusicAttenuation::SetUiVolume(1.0f);
    RuntimeConfigFile::SetUiVolume(1.0f);
    g_audioMuted = false;
    AudioBackend::Instance().SetMuted(false);
    RuntimeConfigFile::SetAudioMuted(false);
    g_attenuateMusicWhenMediaPlays = false;
    RuntimeConfigFile::SetAttenuateMusicWhenMediaPlays(false);
    // Cheats: session-only, so off is both the default and the whole reset.
    if (g_cheatHp) SpmMapSweep::SetInfiniteHp(g_cheatHp = false);
    if (g_cheatCoins) SpmMapSweep::SetMaxCoins(g_cheatCoins = false);
    if (g_cheatFlip) SpmMapSweep::SetInfiniteFlip(g_cheatFlip = false);
    if (g_cheatTokens) SpmMapSweep::SetMaxArcadeTokens(g_cheatTokens = false);
    // Controls: vibration, the keyboard table, and every gamepad style's bindings
    // (kPadStyleCount in virtual_remote.cpp: Xbox, PlayStation, Nintendo).
    g_rumbleEnabled = true;
    PAD_HLE_SetRumbleEnabled(true);  // the live gate, as the Vibration row sets it
    RuntimeConfigFile::SetRumbleEnabled(true);
#if SPM_TOUCH_UI
    RuntimeConfigFile::SetTouchTippi(true);  // a phone has no stick to aim with
    TouchSettings::ResetDefaults();
#elif SPM_PORT_UI
    RuntimeConfigFile::SetTouchTippi(false);  // off is the default (issue #13's row)
#endif
    Keybinds::ResetDefaults();
    for (int style = 0; style < 3; ++style) ResetGamepadBindings(style);
#if SPM_PORT_UI
    RuntimeConfigFile::SetPointerSpeed(RuntimeConfigFile::kPointerSpeedDefault);
    RuntimeConfigFile::SetPointerDeadZone(RuntimeConfigFile::kPointerDeadZoneDefault);
    RuntimeConfigFile::SetPointerInvertX(false);
    RuntimeConfigFile::SetPointerInvertY(false);
    // The Developer page's values.
    g_disabledPostProcessingPaths = 0;
    RuntimeGameGraphicsOptions::SetDisabledPostProcessingPaths(0);
    RuntimeConfigFile::SetDisabledPostProcessingPaths(0);
    g_disableCopyFilter = true;
    aurora_set_disable_copy_filter(true);
    RuntimeConfigFile::SetDisableCopyFilter(true);
    g_crtFilter = 0;
    aurora_set_crt_filter(0);
    RuntimeConfigFile::SetCrtFilter(0);
    g_crtVignette = 0;
    aurora_set_crt_vignette(0);
    RuntimeConfigFile::SetCrtVignette(0);
    g_skipUnreadyPipelines = true;
    aurora_set_skip_unready_pipelines(true);
    RuntimeConfigFile::SetSkipUnreadyPipelines(true);
    SetFrameGraph(false);
    g_audioMixWorker = true;
    AxDspHle::SetMixWorkerEnabled(true);
    RuntimeConfigFile::SetAudioMixWorker(true);
    SetSpinningCoins(true);
    RuntimeConfigFile::SetMenuNotebook(SPM_TOUCH_UI);
    RuntimeConfigFile::Mutable().textureDumps = false;
    RuntimeConfigFile::WriteSetting("video", "texture_dumps", "false");
    // Diagnostics: the switches, then the file, persisted the page's own way.
    swdk::diag_reset_defaults();
    std::fprintf(stderr, "[diag] reset all switches to defaults at present %llu\n",
                 static_cast<unsigned long long>(swdk::diag_present_count()));
    swdk::log_flush();
    WriteDiagFileBack();
#endif
}

#if SPM_PORT_UI
// Bloom and Spinning coins lived on the Developer page until Dec 2026. Both change what a
// player sees in the picture, so they sit with the Display page's Effects now; the keys they
// save are the same as before.
OptRow BloomRow() {
    return {"Bloom", OnOff((RuntimeConfigFile::DisabledPostProcessingPaths(0) & 0x10u) == 0), [](int) {
        // Bloom is bit 0x10 of the disable mask; the row is ON when the bit is CLEAR.
        const uint32_t paths = RuntimeConfigFile::DisabledPostProcessingPaths(0);
        const uint32_t next = (paths & 0x10u) == 0 ? (paths | 0x10u) : (paths & ~0x10u);
        RuntimeGameGraphicsOptions::SetDisabledPostProcessingPaths(next);
        RuntimeConfigFile::SetDisabledPostProcessingPaths(next);
    }, "The game's soft glow around bright areas."};
}

OptRow SpinningCoinsRow() {
    return {"Spinning coins", OnOff(SpinningCoins()), [](int) { SetSpinningCoins(!SpinningCoins()); },
            "Animated tiles such as spinning coins and ? blocks. Turn it off if a tile looks wrong."};
}
#endif

#if SPM_TOUCH_UI
// The Controls page's own part for a phone: the on-screen controls, as on Encore's and Phantom
// Tracks' TOUCH pages, then the phone's motion. TouchPadView and MotionInput read them back.
void AddTouchRows(std::vector<OptRow>& rows, bool touchTippi) {
    using namespace TouchSettings;
    const auto choice = [&rows](Id id, const char* label, std::initializer_list<const char*> names, const char* help) {
        const int at = Get(id), count = int(names.size());
        rows.push_back({label, *(names.begin() + std::min(at, count - 1)), [id, at, count](int d) {
            Set(id, Cycle(at, d == 0 ? 1 : d, count));
        }, help});
    };
    const auto toggle = [&choice](Id id, const char* label, const char* help) { choice(id, label, {"Off", "On"}, help); };
    const auto ask = [&rows](const char* label, Request request, const char* help) {
        rows.push_back({label, "", [request](int d) {
            if (d != 0) return;
            Ask(request);
            SetOptionsOpen(false);
        }, help});
    };
    rows.push_back(SectionHeading("Touch controls"));
    choice(kControls, "On-screen controls", {"Auto", "Always", "Off"},
           "Auto puts them away while a controller is connected. The menu button always stays.");
    ask("Move and resize buttons", Request::EditLayout,
        "Drag any button anywhere, pinch it or use Smaller and Bigger to size it, or hide it. Each button has its own place and size.");
    choice(kMoveWith, "Move with", {"Floating stick", "Fixed stick", "D-pad"},
           "Floating: the stick is wherever your thumb lands in its area. Fixed: it stays where it is drawn.");
    if (Get(kMoveWith) == 0)
        ask("Stick area", Request::StickArea, "Set how much of the screen the floating stick listens to. The rest is free for aiming Tippi.");
    choice(kLook, "Button look", {"Plain", "Paper"}, "Plain: grey and see-through. Paper: coloured discs cut out of paper. Both follow Opacity.");
    choice(kSwapLook, "Swap buttons' look", {"Icons", "Cards"}, "The buttons that change hero and Pixl. Icons: a person or a spark with two arrows round it. Cards: two small cards with a swap badge.");
    choice(kOpacity, "Opacity", {"85%", "60%", "40%", "25%"}, "How solid the buttons are drawn.");
    choice(kSize, "Button size", {"Small", "Normal", "Large", "Largest"}, "All the buttons at once. Move and resize buttons sizes them one by one.");
    toggle(kSwap, "Swap sides", "The stick on the right and the buttons on the left.");
    toggle(kVibrate, "Vibration", "A short tick when you press a button on the screen.");
    if (Get(kMoveWith) != 2) {
        choice(kStickSize, "Stick size", {"Small", "Normal", "Large", "Largest"}, "How big the stick is.");
        choice(kStickPush, "Stick reach", {"Short", "Normal", "Long"}, "How far your thumb goes to a full push.");
        choice(kStickDead, "Stick dead zone", {"Small", "Normal", "Large"}, "How far your thumb goes before Mario moves.");
    }
    if (Get(kMoveWith) == 0) {
        toggle(kStickFollow, "Stick follows thumb", "The stick trails a thumb that goes past its edge, so turning round is always a short push.");
        toggle(kStickHide, "Hide stick until touched", "The stick is only drawn while your thumb is on it.");
    }
    rows.push_back({"Aim Tippi by touch", OnOff(touchTippi), [touchTippi](int) {
        RuntimeConfigFile::SetTouchTippi(!touchTippi);
    }, "Drag anywhere clear of the buttons to aim, let go to examine. In the arcade games, letting go doesn't examine."});
    rows.push_back(SectionHeading("Phone motion"));
    choice(kShake, "Shake the phone", {"Off", "Light", "Normal", "Firm"},
           "Shaking the phone shakes the Wii Remote: stylish moves, action prompts and breaking free. Light needs the least, Firm the most. The SHAKE button always works.");
    toggle(kTilt, "Tilt the phone", "Turn the phone like a steering wheel to tilt the Wii Remote: some arcade games steer that way, and some prompts ask for it.");
}
#endif

std::vector<OptRow> OptionsRows(int tab) {
    std::vector<OptRow> rows;
    if (tab == 0) {
#if SPM_PORT_UI
        rows.push_back(SectionHeading("Speed"));
#endif
        rows.push_back({"Faster menus and loading", OnOff(g_fasterMenus), [](int) {
            g_fasterMenus = !g_fasterMenus;
            RuntimeConfigFile::SetFasterMenus(g_fasterMenus);
        }, "The pause menu, room changes and file loading run at double speed."});
#if SPM_PORT_UI
        rows.push_back(SectionHeading("Saving"));
#endif
        rows.push_back({"Save anywhere", OnOff(g_saveAnywhere), [](int) {
            g_saveAnywhere = !g_saveAnywhere;
            RuntimeConfigFile::SetSaveAnywhere(g_saveAnywhere);
        }, "Adds Save game here, so you don't need a Save Block."});
        if (g_saveAnywhere && SpmMapSweep::Seq() == 2) {
            static constexpr const char* kSave[] = {"Save game", "Saving...", "Save game - saved!", "Save game - can't save right now"};
            rows.push_back({kSave[std::clamp(SpmMapSweep::SaveStatus(), 0, 3)], "", [](int d) {
                if (d == 0 && SpmMapSweep::SaveStatus() != 1) SpmMapSweep::SaveGame();
            }, "Saves to your file like a Save Block. Loading it puts you right here."});
        }
#if SPM_PORT_UI
        rows.push_back(SectionHeading("Quick swap"));
#endif
#if SPM_TOUCH_UI
        const char* swapHelp = "What the swap buttons, and a controller's L3 and R3, do. Cycle: straight to the next character or Pixl. Radial: opens a ring to pick from.";
        constexpr const char* kSwapLabel = "Swap buttons";
#else
        constexpr const char* kSwapLabel = "Stick clicks";
        const char* swapHelp = "Cycle: L3 and R3 move to the next character or Pixl. Radial: they open a ring; pick with the stick or D-pad, A chooses, B backs out. Those two are fixed and do not follow remaps.";
#endif
        rows.push_back({kSwapLabel, g_stickClickRadial ? "Radial" : "Cycle", [](int) {
            g_stickClickRadial = !g_stickClickRadial;
            RuntimeConfigFile::SetStickClickRadial(g_stickClickRadial);
        }, swapHelp});
#if SPM_PORT_UI
        // The rows from here on (language, updates, Prepare graphics, return
        // to title) sit under one System heading; which of them exist
        // depends on the build and the install, so the heading is emitted
        // by the first of them that shows up.
        bool systemHeadingShown = false;
        const auto showSystemHeading = [&rows, &systemHeadingShown] {
            if (!systemHeadingShown) {
                rows.push_back(SectionHeading("System"));
                systemHeadingShown = true;
            }
        };
#endif
#if SPM_REGION_PAL
        {
            // The Wii system language the European disc reads (SC codes 1 en, 2 de, 3 fr, 4 es, 5 it).
            static constexpr const char* kCodes[] = {"en", "de", "fr", "es", "it"};
            static constexpr const char* kNames[] = {"English", "Deutsch", "Francais", "Espanol", "Italiano"};
            const int cur = std::clamp(int(RuntimeConfigFile::Language()) - 1, 0, 4);
#if SPM_PORT_UI
            showSystemHeading();
#endif
            rows.push_back({"Language", kNames[cur], [cur](int d) {
                RuntimeConfigFile::SetLanguage(kCodes[Cycle(cur, d == 0 ? 1 : d, 5)]);
            }, "Takes effect the next time the game starts."});
        }
#endif
        if (!Updater::Current().empty()) {
#if SPM_PORT_UI
            showSystemHeading();
#endif
            using S = Updater::State;
            const S st = Updater::GetState();
            // Button row, not a selector (decided Nov 26): the value stays
            // empty so the row draws as a pressable plate with no cycling
            // value (OptRow: empty value = action row); the state lives in
            // the help text under the card instead. The tap is unchanged.
            // Verifying/Applying get their own display here (the core's
            // state_text already returns "Verifying..."/"Applying...");
            // the Switch glue no longer folds them into Downloading.
            const std::string failHelp = st == S::Failed ? Updater::FailHelp() : std::string();
            const std::string updateHelp =
                st == S::Available ? "Update " + Updater::Latest() + " is ready. Downloads it, then you choose when to restart. Saves and settings are kept."
              : st == S::ReadyToApply ? "Update " + Updater::Latest() + " is downloaded. Select to restart into it now."
              : st == S::Checking ? "Checking... Looking for a new version."
              : st == S::Downloading ? "Downloading... Getting the new version."
              : st == S::Verifying ? "Verifying... Checking the download before it is staged."
              : st == S::Applying ? "Applying... Swapping in the new version files."
              : st == S::UpToDate ? "Up to date (" + Updater::Current() + "). Select Update to check again."
              : st == S::Failed ? (failHelp.empty() ? "Couldn't connect - retry. Tap Update to try again." : failHelp)
                                : "Tap Update to check for a new version.";
            rows.push_back({"Update", "", [](int d) {
                if (d == 0) Updater::Install();
            }, updateHelp});
            // The restart offer (Phase 2): once the download concludes the update is
            // staged and the player chooses. Update (above) accepts: apply and restart
            // into the new version via appletRestartProgram. Later declines: the update
            // stays staged and the offer is made again on the next boot.
            if (st == S::ReadyToApply && !Updater::Applied()) {
                // Button row, like Update above: no cycling value.
                rows.push_back({"Later", "", [](int d) {
                    if (d == 0) Updater::DeclineRestart();
                }, "Keeps the update staged. Tap Update later, or on the next boot, to restart into it."});
            }
#if !SPM_PORT_UI
            // No "Check for updates" toggle on Switch: it persists an auto-check-at-boot
            // preference, and updates there are menu-triggered only, so the toggle would
            // be a lying control (DESIGN.md §6). The backend reports CheckEnabled()=false.
            rows.push_back({"Check for updates", OnOff(Updater::CheckEnabled()), [](int) {
                Updater::SetCheckEnabled(!Updater::CheckEnabled());
            }, "Look for a new version each time the game starts."});
#endif
        }
#if SPM_PORT_UI
        showSystemHeading();
#endif
        {
            // Prepare graphics: the console builds every room's shaders once, ahead of play
            // (spm_prepare_graphics.cpp). The row reads what the sweep is doing.
            const SpmPrepareGraphics::Status pg = SpmPrepareGraphics::GetStatus();
            std::string value;
            if (pg.running) {
                value = "Stop (" + std::to_string(pg.place) + " of " + std::to_string(pg.total) + ")";
            } else if (pg.waiting) {
                value = "Starts when a save is loaded - cancel";
            } else if (pg.complete) {
                value = "Done - run again";
            } else if (pg.place > 1) {
                value = "Continue (" + std::to_string(pg.place) + " of " + std::to_string(pg.total) + ")";
            } else {
                value = "Start";
            }
            const bool active = pg.running || pg.waiting;
            rows.push_back({"Prepare graphics", value, [active](int d) {
                if (d != 0) return;
                if (active) {
                    SpmPrepareGraphics::Stop();
                } else {
                    SpmPrepareGraphics::MarkOffered();
                    SpmPrepareGraphics::Start();
                    SetOptionsOpen(false);
                }
            }, active ? std::string("Compiles every room's effects now so they don't stutter in play. ") + kPrepareStopHint + "; it picks up where it left off."
                      : std::string("Takes 30 to 60 minutes, once. Visits every room so effects never stutter the first time. Your save is copied first and put back after.")});
            rows.back().press = true;
        }
        rows.push_back({"Return to title screen", "", [](int d) {
            if (d != 0) return;
            SpmMapSweep::ReturnToTitle();
            SetOptionsOpen(false);
        }, "Leave the game without saving and go back to the title screen."});
#if SPM_PORT_UI
        const char* resetHelp = "Puts every setting here back to how it ships, the Developer and Diagnostics pages included. Saves are kept"
#if SPM_TOUCH_UI
                                ", and so is where you put the touch buttons"
#endif
                                ". Some display changes need a restart.";
#else
        const char* resetHelp = "Puts every setting here back to how it ships. Saves are kept. Some display changes need a restart.";
#endif
        rows.push_back({"Reset all settings", "", [](int d) {
            if (d != 0) return;
            g_optResetPrompt = true;
            g_optResetChoice = 1;
        }, resetHelp});
#if !SPM_PORT_UI
        // Not on Android either: there is no F10 on a phone, and the app's own menu
        // covers quitting (below). Android is a fullscreen single-window platform.
        rows.push_back({"Developer tools", "", [](int d) {
            if (d != 0) return;
            SetOptionsOpen(false);
            SetTopBarVisible(true);
        }, "Warps, items and flags, for testing. F10 closes it."});
#endif
#if !SPM_PORT_UI
        rows.push_back({"Quit to desktop", "", [](int d) {
            if (d != 0) return;
            g_optQuitPrompt = true;
            g_optQuitChoice = 1;
        }, "Close the game. Anything not saved in-game is lost."});
#endif
#if SPM_TOUCH_UI
        rows.push_back({"Quit game", "", [](int d) {
            if (d != 0) return;
            g_optQuitPrompt = true;
            g_optQuitChoice = 1;
        }, "Back to the start screen. Anything not saved in the game is lost."});
#endif
    } else if (tab == 1) {
        static constexpr const char* kModes[] = {"Windowed", "Fullscreen", "Exclusive fullscreen"};
        g_displayMode = static_cast<int>(aurora_get_display_mode());
#if !SPM_PORT_UI
        rows.push_back({"Window", kModes[std::clamp(g_displayMode, 0, 2)], [](int d) {
            const int mode = d == 0 ? Cycle(g_displayMode, 1, 2) : Cycle(g_displayMode, d, 3);
            aurora_set_display_mode(static_cast<AuroraDisplayMode>(mode));
            g_displayMode = static_cast<int>(aurora_get_display_mode());
            RuntimeConfigFile::SetDisplayMode(std::string(kDisplayModeConfigNames[static_cast<size_t>(g_displayMode)]));
        }, "F11 also switches between a window and fullscreen."});
#endif
        int res = 0;
        for (int i = 0; i < int(kResolutions.size()); ++i)
            if (std::fabs(kResolutions[i].scale - g_resolutionScale) < 0.001f) res = i;
#if defined(__SWITCH__)
        // The Switch screen is 720p docked and handheld (the shim reports 1280x720 in both), and
        // the GPU is fixed, so "a faster GPU" is no advice there: say what the steps cost instead.
        const char* resolutionHelp = "1.5x is the screen's own 720p. Higher smooths edges but slows the game; lower is faster.";
#else
#if SPM_TOUCH_UI
        const char* resolutionHelp = "Auto matches the screen. Higher is sharper, but it is slower and the phone runs warmer.";
#else
        const char* resolutionHelp = "Auto matches your screen. Higher is sharper but needs a faster GPU.";
#endif
#endif
        rows.push_back({"Resolution", kResolutions[res].label, [res](int d) {
            int next = res;
            for (int tries = 0; tries < int(kResolutions.size()); ++tries) {
                next = Cycle(next, d == 0 ? 1 : d, int(kResolutions.size()));
                if (!(IsHighFrameRateMode() && IsHighResolutionScale(kResolutions[next].scale))) break;
            }
            SetResolutionScale(kResolutions[next].scale);
        }, resolutionHelp});
        const int aspectMode = DisplaySettings::Latest().aspect;
        int asp = 0;
        for (int i = 0; i < int(kAspects.size()); ++i)
            if (kAspects[i].mode == aspectMode) asp = i;
#if defined(__SWITCH__)
        // Fill Window is a PC option (windowed and ultrawide output); the Switch picture is
        // fixed, so cycling here steps past it and the help never points at it.
        const char* aspectHelp = "Switching between 4:3 and widescreen takes effect after a restart.";
#else
        const char* aspectHelp = (aspectMode != DisplaySettings::kAspect4x3) != DisplaySettings::GameWidescreen()
                                     ? "Switching between 4:3 and widescreen takes effect after a restart."
                                     : SPM_TOUCH_UI ? "Fill screen uses all of a wide phone's screen."
                                     : "Fill Window uses every pixel of wide and ultrawide screens.";
#endif
        rows.push_back({"Aspect ratio", kAspects[asp].label, [asp](int d) {
            int next = Cycle(asp, d == 0 ? 1 : d, int(kAspects.size()));
#if defined(__SWITCH__)
            if (kAspects[next].mode == DisplaySettings::kAspectFill)
                next = Cycle(next, d == 0 ? 1 : d, int(kAspects.size()));
#endif
            SetAspectMode(kAspects[next].mode);
        }, aspectHelp});
        // No Frame rate row on Switch: the output is 60 Hz, so the 120 option cannot apply.
#if !defined(__SWITCH__)
        static constexpr const char* kRates[] = {"60 FPS (original)", "120 FPS"};
        rows.push_back({"Frame rate", kRates[g_frameInterpolationMode], [](int d) {
            SetFrameInterpolationMode(Cycle(std::min(g_frameInterpolationMode, 1), d == 0 ? 1 : d, 2));  // 60 or 120
        }, "Above 60, extra frames are made between the game's own for smoother motion."});
#endif
        // No V-Sync row on Switch: the toggle only picks the WebGPU surface's present mode,
        // and the Switch build has no surface (the deko3d swapchain's interval is fixed at 1),
        // so the row could not change the thing it names.
#if !SPM_PORT_UI
        rows.push_back({"V-Sync", OnOff(g_vsync.load()), [](int) { SetVSync(!g_vsync.load()); },
                        "Stops screen tearing. Turn it off only if your screen syncs itself (G-Sync, FreeSync)."});
#endif
        rows.push_back({"FPS counter", OnOff(g_showFps), [](int) { SetShowFps(!g_showFps); }, 
#if SPM_TOUCH_UI
                        "Shows the frame rate at the top right. The dot turns orange when the game falls behind."
#else
                        "Shows the frame rate in a corner of the screen."
#endif
                        });
#if SPM_PORT_UI
        // The CRT post filter and its companion vignette, applied by the deko3d
        // present to the finished picture: JSRF NX's steps and scale, off by
        // default, live on the next frame. This menu calls its graphics page
        // Display; the rows sit with the other picture rows, the same reason
        // Texture replacements moved here from Developer.
        {
            static constexpr const char* kCrtLevels[] = {"Off", "Low", "Med", "High", "Max"};
            const int crtFilter = RuntimeConfigFile::CrtFilter(0);
            rows.push_back({"CRT filter", kCrtLevels[crtFilter], [crtFilter](int d) {
                const int next = Cycle(crtFilter, d == 0 ? 1 : d, 5);
                aurora_set_crt_filter(next);
                RuntimeConfigFile::SetCrtFilter(next);
            }, "Scanlines, an aperture grille and a colour grade, in five steps. Off costs nothing."});
            const int crtVignette = RuntimeConfigFile::CrtVignette(0);
            rows.push_back({"Vignette", kCrtLevels[crtVignette], [crtVignette](int d) {
                const int next = Cycle(crtVignette, d == 0 ? 1 : d, 5);
                aurora_set_crt_vignette(next);
                RuntimeConfigFile::SetCrtVignette(next);
            }, "Darkens the picture's corners, to go with the CRT filter."});
        }
#endif
#if SPM_PORT_UI
        // Texture replacements lived on the Developer page until Nov 2026. It gates the button
        // icons and prompt pictures a player sees, so it belongs with the other picture rows;
        // a player who lost their prompts would look here, not on a page called Developer.
        // Switch only: on PC the launcher owns this key.
        const bool texReplacements = RuntimeConfigFile::TextureReplacements(true);
        rows.push_back({"Texture replacements", OnOff(texReplacements), [texReplacements](int) {
            // No Set* wrapper exists for this key (the PC launcher owns it
            // there), so the row does what a setter does: update the live
            // config, then write the file through WriteSetting. The
            // replacement index itself is built once at startup, so the
            // flip only takes effect on the next launch (the row says so).
            RuntimeConfigFile::Mutable().textureReplacements = !texReplacements;
            RuntimeConfigFile::WriteSetting("video", "texture_replacements", !texReplacements ? "true" : "false");
        }, "In-game button prompts, the Controls panel and texture packs. This menu's button icons stay. Needs a restart."});
#if SPM_TOUCH_UI
        // The two pages a finger works. Both are the Notebook look, so there is no Classic here:
        // its rows are half a fingertip tall.
        rows.push_back({"Menu layout", TouchSettings::Get(TouchSettings::kMenuFull) ? "Full screen" : "Beside the game", [](int) {
            TouchSettings::Set(TouchSettings::kMenuFull, !TouchSettings::Get(TouchSettings::kMenuFull));
            g_optTouchRow = -2;  // the rows moved: keep this one in view
        }, "Beside the game keeps the picture in view, so you see a change as you make it. Full screen shows every page's tab and more rows."});
#else
        rows.push_back({"Menu look", RuntimeConfigFile::MenuNotebook(SPM_TOUCH_UI) ? "Notebook" : "Classic", [](int) {
            RuntimeConfigFile::SetMenuNotebook(!RuntimeConfigFile::MenuNotebook(SPM_TOUCH_UI));
        }, "Classic, or Notebook: a notebook page with bookmark tabs and help on a taped note."});
#endif
        // Grouped the way the Notebook proposal laid the page out (Dec 2026): what the picture
        // is, the effects on it, and what is drawn over it. The rows above are built in the
        // order they always were and only placed here, so each row's code and saved key stay
        // as they were; a row this list does not name still shows, at the end.
        {
            std::vector<OptRow> built = std::move(rows);
            rows.clear();
            auto take = [&built, &rows](const char* label) {
                for (auto it = built.begin(); it != built.end(); ++it)
                    if (it->label == label) {
                        rows.push_back(std::move(*it));
                        built.erase(it);
                        return;
                    }
            };
            rows.push_back(SectionHeading("Picture"));
            take("Resolution");
            take("Aspect ratio");
            take("Frame rate");
            take("Texture replacements");
            rows.push_back(SectionHeading("Effects"));
            rows.push_back(BloomRow());
            rows.push_back(SpinningCoinsRow());
            take("CRT filter");
            take("Vignette");
            rows.push_back(SectionHeading("On screen"));
            take("FPS counter");
            take("Menu look");
            take("Menu layout");
            for (OptRow& row : built) rows.push_back(std::move(row));
        }
#endif
    } else if (tab == 2) {
        rows.push_back({"Master volume", Percent(g_audioVolumePercent), [](int d) {
            StepVolume(g_audioVolumePercent, d, [](float v) { AudioBackend::Instance().SetMasterVolume(v); },
                       [](float v) { return RuntimeConfigFile::SetAudioVolume(v); });
        }, "The overall loudness of all sound. Applies at once."});
        rows.push_back({"Music", Percent(g_musicVolumePercent), [](int d) {
            StepVolume(g_musicVolumePercent, d, [](float v) { MusicAttenuation::SetMusicVolume(v); },
                       [](float v) { return RuntimeConfigFile::SetMusicVolume(v); });
        }, "How loud the music is. Applies at once."});
        rows.push_back({"Sound effects", Percent(g_soundEffectsVolumePercent), [](int d) {
            StepVolume(g_soundEffectsVolumePercent, d, [](float v) { MusicAttenuation::SetSoundEffectsVolume(v); },
                       [](float v) { return RuntimeConfigFile::SetSoundEffectsVolume(v); });
        }, "How loud sound effects are. Applies at once."});
        rows.push_back({"Voices", Percent(g_voicesVolumePercent), [](int d) {
            StepVolume(g_voicesVolumePercent, d, [](float v) { MusicAttenuation::SetVoicesVolume(v); },
                       [](float v) { return RuntimeConfigFile::SetVoicesVolume(v); });
        }, "How loud voices are. Applies at once."});
#if SPM_PORT_UI
        // UI volume lived on the Developer page until Nov 2026; it is a volume like the four
        // above (same backing value, same Config.toml key), so it belongs with them.
        const int uiVolume = std::clamp(static_cast<int>(std::lround(RuntimeConfigFile::UiVolume(1.0f) * 100.0f)), 0, 100);
        rows.push_back({"UI volume", Percent(uiVolume), [uiVolume](int d) {
            int percent = std::clamp(uiVolume + (d == 0 ? 10 : d * 10), 0, 100);
            if (d == 0 && percent == 100) percent = 0;
            // The apply + persist pair is the PC Audio handler's own calls.
            const float value = static_cast<float>(percent) / 100.0f;
            MusicAttenuation::SetUiVolume(value);
            RuntimeConfigFile::SetUiVolume(value);
        }, "Controls the loudness of menu and interface sounds."});
#endif
#if SPM_PORT_UI
        const char* muteHelp = "Silences all sound. The volumes keep their levels.";
#else
        const char* muteHelp = "The \\ key mutes and unmutes at any time.";
#endif
        rows.push_back({"Mute", OnOff(g_audioMuted), [](int) {
            g_audioMuted = !g_audioMuted;
            AudioBackend::Instance().SetMuted(g_audioMuted);
            RuntimeConfigFile::SetAudioMuted(g_audioMuted);
        }, muteHelp});
    } else if (tab == 4) {
#if SPM_PORT_UI
        rows.push_back(SectionHeading("Player"));
#endif
        rows.push_back({"Infinite HP", OnOff(g_cheatHp), [](int) { SpmMapSweep::SetInfiniteHp(g_cheatHp = !g_cheatHp); },
                        "Your HP stays full."});
        rows.push_back({"999 coins", OnOff(g_cheatCoins), [](int) { SpmMapSweep::SetMaxCoins(g_cheatCoins = !g_cheatCoins); },
                        "Your coins stay at 999."});
        {
            // Cycle anywhere: each press switches to the next character at once, even where the game's own
            // character menu is off (one not met yet joins first).
            static constexpr const char* kChars[] = {"Mario", "Peach", "Bowser", "Luigi"};
            SpmMapSweep::RequestState();
            SpmMapSweep::DebugState st;
            const int current = SpmMapSweep::GetState(st) && st.curChar >= 216 && st.curChar <= 219 ? st.curChar - 216 : 0;
            rows.push_back({"Character", kChars[current], [current](int d) {
                SpmMapSweep::SwitchCharacter(Cycle(current, d == 0 ? 1 : d, 4));
            }, "Switches character right away, anywhere."});
        }
        rows.push_back({"Infinite 3D time", OnOff(g_cheatFlip), [](int) { SpmMapSweep::SetInfiniteFlip(g_cheatFlip = !g_cheatFlip); },
                        "Mario can stay flipped into 3D as long as he likes."});
        rows.push_back({"9999 arcade tokens", OnOff(g_cheatTokens), [](int) { SpmMapSweep::SetMaxArcadeTokens(g_cheatTokens = !g_cheatTokens); },
                        "For Mr. Game Guy's arcade in Flipside."});
#if SPM_PORT_UI
        rows.push_back(SectionHeading("Stats and items"));
#endif
        rows.push_back({"Score +10,000", "", [](int d) { if (d == 0) SpmMapSweep::AddScore(10000); },
                        "Adds 10,000 points to your score; levels go up as the game counts them."});
        rows.push_back({"Attack +1", "", [](int d) { if (d == 0) SpmMapSweep::AddAttack(1); }, "Stronger stomps and hits. Saved with your game."});
        rows.push_back({"Max HP +5", "", [](int d) { if (d == 0) SpmMapSweep::AddMaxHp(5); }, "Also refills your HP. Saved with your game."});
        {
            // Every usable item and dish (ids 65-215), picked with left / right and given with A / 2.
            static std::vector<const DebugItemName*> items;
            if (items.empty())
                for (const auto& item : kDebugItems)
                    if (item.id >= 65 && item.id <= 215) items.push_back(&item);
            static int s_item = 0;
            const DebugItemName* item = items[static_cast<size_t>(std::clamp(s_item, 0, int(items.size()) - 1))];
            const int count = int(items.size());
            rows.push_back({"Give item", DebugName(*item), [item, count](int d) {
                if (d != 0) { s_item = Cycle(s_item, d, count); return; }
                SpmMapSweep::AddItem(item->id);
            }, SPM_TOUCH_UI ? "The arrows pick an item or dish; tap its name to put it in your bag (it holds 10)."
                            : "Left / right picks an item or dish, Select puts it in your bag (it holds 10)."});
        }
        rows.push_back({"All catch cards", "", [](int d) { if (d == 0) SpmMapSweep::AddItemRange(282, 537); },
                        "Every card in the card collection. Saved with your game."});
        rows.push_back({"All maps", "", [](int d) { if (d == 0) SpmMapSweep::AddItemRange(234, 281); },
                        "Every treasure map. Saved with your game."});
        rows.push_back({"Unlock all characters and Pixls", "", [](int d) {
            if (d == 0) for (int id = 217; id <= 231; ++id) SpmMapSweep::Unlock(id, id >= 220);
        }, "Peach, Bowser, Luigi and every Pixl join you. This is saved with your game."});
        static std::vector<const char*> groups;
        if (groups.empty())
            for (const auto& room : kWarpRooms)
                if (groups.empty() || std::strcmp(groups.back(), room.group) != 0) groups.push_back(room.group);
        std::vector<const WarpRoom*> rooms;
        for (const auto& room : kWarpRooms)
            if (std::strcmp(room.group, groups[static_cast<size_t>(g_warpGroup)]) == 0) rooms.push_back(&room);
        g_warpRoom = std::clamp(g_warpRoom, 0, std::max(0, int(rooms.size()) - 1));
#if SPM_PORT_UI
        rows.push_back(SectionHeading("Warp"));
#endif
        rows.push_back({"Warp: area", groups[static_cast<size_t>(g_warpGroup)], [](int d) {
            g_warpGroup = Cycle(g_warpGroup, d == 0 ? 1 : d, int(groups.size()));
            g_warpRoom = 0;
        }, "Pick an area, then a room below."});
        const WarpRoom* room = rooms.empty() ? nullptr : rooms[static_cast<size_t>(g_warpRoom)];
        const int roomCount = int(rooms.size());
        rows.push_back({"Warp: room", room ? room->label : "-", [room, roomCount](int d) {
            if (d != 0) { g_warpRoom = Cycle(g_warpRoom, d, std::max(1, roomCount)); return; }
            if (!room || SpmMapSweep::Seq() != 2) return;
            SetOptionsOpen(false);
            SpmMapSweep::RequestWarp(room->map, room->door, nullptr);
        }, SPM_TOUCH_UI ? "Tap the room's name to go there. Story progress is not changed."
                       : "Select to go there. Story progress is not changed."});
        // Gecko codes (Dolphin .ini files in the cheats folder or a mod): each one on or off.
        static std::vector<ModRuntime::CheatCode> codes;
        codes = ModRuntime::CheatCodes();
#if SPM_PORT_UI
        if (!codes.empty()) rows.push_back(SectionHeading("Codes"));
#endif
        for (const auto& code : codes) {
            const std::string name = code.name;
            const bool on = code.enabled;
            rows.push_back({"Code: " + name, code.supported ? OnOff(on) : "Can't run", [name, on](int) {
                ModRuntime::SetCheatEnabled(name, !on);
            }, code.note.c_str()});
        }
#if SPM_TOUCH_UI
        rows.push_back({"Add a cheats file", "", [](int d) {
            if (d == 0) TouchSettings::Ask(TouchSettings::Request::AddCheats);
        }, "Pick a Dolphin game .ini with Gecko codes for R8PE01. They show up here after a restart."});
#endif
#if !SPM_PORT_UI
        rows.push_back({"Open the cheats folder", "", [](int d) {
            if (d == 0) SDL_OpenURL(("file:///" + ModRuntime::CheatFolder()).c_str());
        }, "Put Gecko codes in R8PE01.ini (a Dolphin game .ini). They show up after a restart."});
#endif
    } else if (tab == 5) {
        const std::vector<ModInstall::Mod> mods = ModInstall::List();
        for (const ModInstall::Mod& mod : mods) {
            const std::string name = mod.name;
            const bool on = mod.enabled;
            rows.push_back({name, OnOff(on), [name, on](int) { ModInstall::SetEnabled(name, !on); },
                            "Changes apply the next time the game starts."});
        }
#if SPM_PORT_UI
        // The folder row that explains this page on PC is not shown on
        // Switch, so with no mods installed the page would be empty.
#if SPM_TOUCH_UI
        rows.push_back({"Add a mod", "", [](int d) {
            if (d == 0) TouchSettings::Ask(TouchSettings::Request::AddMod);
        }, "Pick a mod's .zip. It installs and shows up here on the next start."});
#else
        if (mods.empty()) {
            rows.push_back({"No mods installed", "", [](int) {},
                            "Put a mod's .zip or folder in switch/spm-nx/UserData/mods on the SD card. It installs and shows up here on the next start."});
        }
#endif
#endif
#if !SPM_PORT_UI
        rows.push_back({"Open the mods folder", "", [](int d) {
            if (d != 0) return;
            std::error_code ec;
            std::filesystem::create_directories(ModInstall::Folder(), ec);
            SDL_OpenURL(("file:///" + RuntimeConfigFile::PathToUtf8(ModInstall::Folder())).c_str());
        }, "Put a mod's .zip or folder here. It installs on the next start."});
#endif
    } else if (tab == 6) {
#if SPM_PORT_UI
        // This port's own page: the Developer shell's renderer and audio
        // rows, with the shell's labels and the same getter / apply calls.
        rows.push_back(SectionHeading("Picture"));
        const bool copyFilter = RuntimeConfigFile::DisableCopyFilter(true);
        rows.push_back({"Disable copy filter", OnOff(copyFilter), [copyFilter](int) {
            aurora_set_disable_copy_filter(!copyFilter);
            RuntimeConfigFile::SetDisableCopyFilter(!copyFilter);
        }, "Skips the slight vertical blur the game puts on the finished picture, so it looks sharper. Copies into textures keep it."});
        const bool skipDraws = RuntimeConfigFile::SkipUnreadyPipelines(true);
        rows.push_back({"Skip draws while shaders compile", OnOff(skipDraws), [skipDraws](int) {
            aurora_set_skip_unready_pipelines(!skipDraws);
            RuntimeConfigFile::SetSkipUnreadyPipelines(!skipDraws);
        }, "Skips a draw while its shader compiles instead of pausing. No hitches, but an effect may be missing briefly."});
        rows.push_back({"Frame graph", OnOff(FrameGraph()), [](int) { SetFrameGraph(!FrameGraph()); },
                        "Adds a graph of the last 180 frame times to the FPS overlay."});
        rows.push_back(SectionHeading("Audio"));
        const bool mixWorker = RuntimeConfigFile::AudioMixWorkerEnabled(true);
        rows.push_back({"Audio mix worker", OnOff(mixWorker), [mixWorker](int) {
            AxDspHle::SetMixWorkerEnabled(!mixWorker);
            RuntimeConfigFile::SetAudioMixWorker(!mixWorker);
        }, "Mixes the game's audio on a worker thread. Turn it off if you hear a problem."});
        rows.push_back(SectionHeading("Textures and cache"));
        const bool texDumps = RuntimeConfigFile::TextureDumps(false);
        rows.push_back({"Texture dumps", OnOff(texDumps), [texDumps](int) {
            // Same shape as Texture replacements above; main.cpp reads the
            // pair once while Aurora initializes.
            RuntimeConfigFile::Mutable().textureDumps = !texDumps;
            RuntimeConfigFile::WriteSetting("video", "texture_dumps", !texDumps ? "true" : "false");
        }, "Saves textures that have no replacement to Cache/texture_dumps, named for making replacements. Needs Texture replacements on and a restart."});
        rows.push_back({"Clear shader cache",
                        g_clearCacheState == 1 ? "Press again to clear"
                        : g_clearCacheState == 2 ? "Armed for next launch"
                                                 : "",
                        [](int d) {
            if (d != 0) return;
            if (g_clearCacheState == 2) return;  // already armed; the value column says so
            if (g_clearCacheState == 0) {
                // First press only arms. HandleOptionsInput cancels the arm if the selection
                // moves off this row, and SetOptionsOpen cancels it if the menu closes.
                g_clearCacheState = 1;
                g_clearCacheArmTab = 6;
                g_clearCacheArmRow = g_optRow;
                return;
            }
            g_clearCacheState = 2;
            // The cache cannot be deleted from inside a running session:
            // shaders.cpp appends a record for every shader compiled, all
            // session long, so the next compile would recreate the file (and
            // recreate it headerless, to be discarded at load anyway). Leave
            // the sentinel instead (path must match kClearPath in
            // switch/deko/shaders.cpp); shaders_init deletes cache + sentinel
            // before the cache is read on the next launch.
#if SPM_TOUCH_UI
            // The app looks for this before the game starts (AppFiles.clearShaderCacheIfAsked).
            const std::string sentinel =
                RuntimeConfigFile::PathToUtf8(RuntimeConfigFile::ApplicationDataDirectory() / "shader_cache.clear");
            FILE* file = std::fopen(sentinel.c_str(), "w");
#else
            FILE* file = std::fopen("/switch/spm-nx/UserData/dksh_cache.clear", "w");
#endif
            if (file != nullptr) {
                std::fclose(file);
            } else {
                std::fprintf(stderr, "[diag] menu: could not write the clear-cache marker\n");
            }
        }, "Deletes the shader cache at the next launch. Press twice to confirm. For a cache that has gone wrong."});
#endif
    } else if (tab == 7) {
#if SPM_PORT_UI
        // The deko renderer's diagnostic switches, then the log actions.
        // Flipping one writes the set back to dk_diag.txt, updating the known keys' lines in
        // place and leaving the rest of the file (comments, unknown keys) as the player left it.
        // The switches render under the headings kDiagRows carries (the same headings the
        // generated dk_diag.txt template groups them under); the builder used to ignore
        // row.group and show all nineteen rows as one flat list.
        static constexpr const char* kGxModes[] = {"Off", "Records", "Deferred", "Threaded"};
        bool gxLadderShown = false;
#if SPM_TOUCH_UI
        constexpr const char* kGxModeHelp = "Off: graphics calls run on the game's thread. Records: recorded and replayed at once. Deferred: replayed when the game needs an answer. Threaded: replayed on another core, as the Switch version does. From the next frame; step down if anything breaks.";
#else
        constexpr const char* kGxModeHelp = "Off: GX calls run on the game thread. Records: recorded and replayed at once. Deferred: replayed when the game needs GX state back. Threaded: replayed on core 2 (experimental). From the next frame; step down if anything breaks.";
#endif
        for (int n = 0; n < kDiagCount; ++n) {
            const DiagRow& row = kDiagRows[n];
            // The three GX keys are not rows of their own: they are one ladder (the
            // "GX worker mode" row, emitted where the first of them sits in the table, under
            // the Threads heading), and three toggles for one ladder lied twice over,
            // no-op flips under a stronger rung and a file state that read as broken.
            if (std::strcmp(row.key, "gxworker") == 0 || std::strcmp(row.key, "gxdefer") == 0 ||
                std::strcmp(row.key, "gxthread") == 0) {
                if (!gxLadderShown) {
                    gxLadderShown = true;
                    const int gxMode = GxWorkerMode();
                    rows.push_back({"GX worker mode", kGxModes[gxMode], [gxMode](int d) {
                        SetGxWorkerMode(Cycle(gxMode, d == 0 ? 1 : d, 4));
                    }, kGxModeHelp});
                }
                continue;
            }
            if (row.group != nullptr) rows.push_back(SectionHeading(row.group));
            const bool on = swdk::diag_get(row.key);
            rows.push_back({row.label, OnOff(on), [n, on](int) { SetDiagKey(n, !on); }, row.help});
        }
        rows.push_back(SectionHeading("Log actions"));
#if SPM_TOUCH_UI
        rows.push_back({"Share logs", "", [](int d) {
            if (d != 0) return;
            swdk::diag_flush_all("share");
            TouchSettings::Ask(TouchSettings::Request::ShareLogs);
        }, "Packs the last few runs' logs into a .zip and opens the phone's share sheet. No save or game file goes in it."});
#endif
        rows.push_back({"Flush logs", "", [](int d) {
            if (d == 0) swdk::diag_flush_all("menu");
        }, SPM_TOUCH_UI ? "Writes buffered diagnostic output to the log now, plus the timers' partial window if they are on."
                        : "Writes buffered diagnostic output to stderr.log now, plus the timers' partial window if they are on."});
        rows.push_back({"Mark log", "", [](int d) {
            if (d != 0) return;
            // diag_cmd_poll's mark, verbatim format: the line, then the flush.
            std::fprintf(stderr, "[diag] mark \"%s\" at present %llu\n", "menu",
                         static_cast<unsigned long long>(swdk::diag_present_count()));
            swdk::diag_flush_all("mark");
        }, "Writes a 'menu' marker to the log at this frame, so the moment is easy to find."});
#endif
    } else {
#if !SPM_PORT_UI
        // No Vibration row on Switch: SPM never sends a motor command there (WPADControlMotor is
        // a stub, and the PAD route only serves players 2-4), so the toggle changed nothing.
        rows.push_back({"Vibration", OnOff(g_rumbleEnabled), [](int) {
            g_rumbleEnabled = !g_rumbleEnabled;
            PAD_HLE_SetRumbleEnabled(g_rumbleEnabled);
            RuntimeConfigFile::SetRumbleEnabled(g_rumbleEnabled);
            if (!g_rumbleEnabled) {
                constexpr std::array<uint32_t, PAD_MAX_CONTROLLERS> stopAll{
                    PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD,
                };
                PADControlAllMotors(stopAll.data());
            }
        }, "Controller rumble."});
#endif
#if SPM_PORT_UI
        // Handheld touchscreen aiming for Tippi's pointer (issue #13): a drag aims,
        // letting go examines. Off by default; the row writes [input] touch_tippi,
        // the same store the neighbouring input rows use.
        const bool touchTippi = RuntimeConfigFile::TouchTippi(SPM_TOUCH_UI);
#if SPM_TOUCH_UI
        AddTouchRows(rows, touchTippi);
        rows.push_back(SectionHeading("Controller pointer"));
#else
        rows.push_back({"Touch Tippi", OnOff(touchTippi), [touchTippi](int) {
            RuntimeConfigFile::SetTouchTippi(!touchTippi);
        }, "Handheld: drag on the touchscreen to aim Tippi, let go to examine. In the arcade games, letting go doesn't examine."});
#endif
        // The right stick's pointer feel ([input] pointer_*, read by VirtualRemote::UpdatePointer
        // every frame, so each step applies at once). Confirm steps up like Left/Right do and
        // wraps at the top, the same as the volume rows.
        const int pointerSpeed = RuntimeConfigFile::PointerSpeed();
        rows.push_back({"Pointer speed", Percent(pointerSpeed), [pointerSpeed](int d) {
            int next = pointerSpeed + (d == 0 ? 10 : d * 10);
            if (d == 0 && pointerSpeed >= RuntimeConfigFile::kPointerSpeedMax) next = RuntimeConfigFile::kPointerSpeedMin;
            RuntimeConfigFile::SetPointerSpeed(next);
        }, "How fast the right stick moves Tippi's pointer. 100% is how it always felt."});
        const int pointerDeadZone = RuntimeConfigFile::PointerDeadZone();
        rows.push_back({"Pointer dead zone", Percent(pointerDeadZone), [pointerDeadZone](int d) {
            int next = pointerDeadZone + (d == 0 ? 5 : d * 5);
            if (d == 0 && pointerDeadZone >= RuntimeConfigFile::kPointerDeadZoneMax)
                next = RuntimeConfigFile::kPointerDeadZoneMin;
            RuntimeConfigFile::SetPointerDeadZone(next);
        }, "How far the right stick has to move before the pointer comes up. Raise it if the pointer appears on its own."});
        const bool pointerInvertX = RuntimeConfigFile::PointerInvertX();
        rows.push_back({"Invert pointer left/right", OnOff(pointerInvertX), [pointerInvertX](int) {
            RuntimeConfigFile::SetPointerInvertX(!pointerInvertX);
        }, "Pushing the right stick left moves the pointer right, and the other way round."});
        const bool pointerInvertY = RuntimeConfigFile::PointerInvertY();
        rows.push_back({"Invert pointer up/down", OnOff(pointerInvertY), [pointerInvertY](int) {
            RuntimeConfigFile::SetPointerInvertY(!pointerInvertY);
        }, "Pushing the right stick up moves the pointer down, and the other way round."});
#endif
#if !SPM_PORT_UI
        const int capturing = Keybinds::Capturing();
        for (int action = 0; action < Keybinds::kActionCount; ++action) {
            rows.push_back({std::string("Keyboard: ") + Keybinds::ActionName(action),
                            capturing == action ? "Press a key..." : Keybinds::KeyLabel(action), [action](int d) {
                if (d == 0) Keybinds::BeginCapture(action);
            }, "Select it, then press the new key. Escape keeps the old one."});
        }
        rows.push_back({"Keyboard: reset to default keys", "", [](int d) { if (d == 0) Keybinds::ResetDefaults(); }, ""});
#endif
#if !SPM_PORT_UI
        // The Controller rows remap the PAD route, which in this game serves players 2-4. On the
        // Switch build they are cut (decided Nov 1): SPM is single-player, player 1's pad
        // is the Gamepad list below, and showing both lists side by side confused the menu.
        for (int i = 0; i < int(std::size(kPadRows)); ++i) {
            rows.push_back({std::string("Controller: ") + kPadRows[i].label,
                            g_optPadCapture == i ? "Press a button..." : PadBindingLabel(kPadRows[i].target), [i](int d) {
                if (d != 0) return;
                const int index = PADGetIndexForPort(static_cast<uint32_t>(g_controllerPort));
                if (index < 0 || !PADGetSDLGamepadForIndex(static_cast<uint32_t>(index))) return;
                BeginRebind(RebindKind::Controller, kPadRows[i].target, kPadRows[i].label);
                g_rebind.openPopup = false;  // picked here, not in the developer window
                g_optPadCapture = i;
            }, "Select, then press the controller button. Needs a connected controller."});
        }
#endif
#if SPM_PORT_UI
        // Player 1's own gamepad table ([gamepad] in Config.toml). The
        // Controller rows above remap the PAD route, which in this game
        // serves players 2-4; player 1's pad is read through this table
        // (virtual_remote's GamepadIntent), so this block is the one that
        // remaps the pad in hand. One row per action under section
        // headings, drawn as a table with a cell per slot: left and right
        // pick the cell, select starts a capture for that cell only. A
        // change writes through and applies at once.
        {
            const int index = PADGetIndexForPort(static_cast<uint32_t>(g_controllerPort));
            auto* pad = index >= 0 ? PADGetSDLGamepadForIndex(static_cast<uint32_t>(index)) : nullptr;
            const int style = pad != nullptr ? VirtualRemote::PadStyleOf(pad) : 2;
            EnsureControlsUsable(style);
            // The shown actions, in display order, under their headings.
            // Tilt left/right (actions 8 and 9) get no rows (decided
            // Nov 1): SPM's main game never reads tilt, their
            // defaults are unbound, and the arcade games that steer by
            // tilt take it from the left stick and the motion sensor. The
            // reset row below still covers them.
            constexpr struct {
                const char* heading;
                int actions[4];
                int count;
            } kSections[] = {
                {"Movement", {0, 1, 2, 3}, 4},
                {"Actions", {4, 5, 6, 7}, 4},
                {"System", {10, 11, -1, -1}, 2},
            };
            // Every shown action's names, resolved once for the page: a
            // row's text also notes a name another action shares.
            std::vector<std::pair<int, std::vector<std::string>>> shown;
            for (const auto& section : kSections)
                for (int i = 0; i < section.count; ++i)
                    shown.push_back({section.actions[i], GamepadBindingNames(style, section.actions[i])});
            const auto namesFor = [&shown](int action) -> const std::vector<std::string>& {
                for (const auto& entry : shown)
                    if (entry.first == action) return entry.second;
                static const std::vector<std::string> kEmpty;
                return kEmpty;
            };
            for (const auto& section : kSections) {
                OptRow heading;
                heading.label = section.heading;
                heading.heading = true;
                heading.step = [](int) {};
                rows.push_back(heading);
                for (int i = 0; i < section.count; ++i) {
                    const int action = section.actions[i];
                    const std::vector<std::string>& names = namesFor(action);
                    // One cell per slot: the slot's label, "-" when the slot
                    // is empty, "Press a button..." in the cell a capture is
                    // armed for.
                    const auto cellNote = [&](int slot) {
                        if (g_optGamepadCapture == action * 4 + slot || slot >= static_cast<int>(names.size()))
                            return std::string();
                        std::string note = GamepadSlotCellNote(action, names[static_cast<size_t>(slot)], shown);
                        if (slot == 2 && names.size() > 3)  // hand-edited extras counted, never hidden
                            note += (note.empty() ? "" : " ") +
                                    std::string("(+" + std::to_string(names.size() - 3) + " more)");
                        return note;
                    };
                    const auto cellText = [&](int slot) {
                        if (g_optGamepadCapture == action * 4 + slot) return std::string("Press a button...");
                        if (slot >= static_cast<int>(names.size())) return std::string("not set");
                        std::string text = GamepadSlotCellText(style, action, names[static_cast<size_t>(slot)], shown);
                        if (slot == 2 && names.size() > 3)
                            text += " (+" + std::to_string(names.size() - 3) + " more)";
                        return text;
                    };
                    const bool capturing = g_optGamepadCapture >= action * 4 && g_optGamepadCapture < action * 4 + 4;
                    OptRow row;
                    row.label = kGamepadActionLabels[action];
                    row.cells = true;
                    row.cellCount = controls_model::CellCount(names.size());
                    row.value = cellText(0);
                    row.value2 = cellText(1);
                    if (row.cellCount > 2) row.value3 = cellText(2);
                    row.cellStyle = style;
                    for (int slot = 0; slot < row.cellCount; ++slot) {
                        // Not set and a capture in progress keep their words;
                        // a live input carries its token for the Kenney icon.
                        if (g_optGamepadCapture == action * 4 + slot || slot >= static_cast<int>(names.size()))
                            continue;
                        row.cellTokens[slot] = names[static_cast<size_t>(slot)];
                        row.cellNotes[slot] = cellNote(slot);
                    }
                    row.step = [action](int d) {
                        // Confirm only: left and right move the cell focus
                        // (HandleOptionsInput spends them there, so step
                        // never sees them for a table row).
                        if (d != 0) return;
                        const int index = PADGetIndexForPort(static_cast<uint32_t>(g_controllerPort));
                        if (index < 0 || !PADGetSDLGamepadForIndex(static_cast<uint32_t>(index))) return;
                        const int idx = action * 4 + g_optGamepadCol;
                        BeginRebind(RebindKind::Gamepad, static_cast<uint16_t>(idx), kGamepadActionLabels[action]);
                        g_rebind.openPopup = false;  // picked here, not in the developer window
                        g_optGamepadCapture = idx;
                    };
                    // Help from the resolved truth, including why the
                    // guard keeps a last button (controls_model.h).
#if SPM_TOUCH_UI
                    static const char* const kRowHelp[12] = {
                        "The left stick always moves too. Tap a slot, then press the button for it.",
                        "The left stick always moves too. Tap a slot, then press the button for it.",
                        "The left stick always moves too. Tap a slot, then press the button for it.",
                        "The left stick always moves too. Tap a slot, then press the button for it.",
                        "Jumps, and confirms in menus with Flip. Jump and Flip together must keep one button Cancel does not use, or menus could not be confirmed.",
                        "Uses your Pixl, and backs out of menus. Its last button cannot be cleared.",
                        "Flips between 2D and 3D, works Tippi (right stick aims), and confirms in menus with Jump.",
                        "Stylish moves and breaking free. Shaking the controller works too if it has motion.",
                        "", "",
                        "Opens the pause menu. Its last button cannot be cleared.",
                        "A short press opens the controls panel. Holding it opens Options.",
                    };
#else
                    static const char* const kRowHelp[12] = {
                        "The left stick always moves too. Left and right pick the slot; select sets it.",
                        "The left stick always moves too. Left and right pick the slot; select sets it.",
                        "The left stick always moves too. Left and right pick the slot; select sets it.",
                        "The left stick always moves too. Left and right pick the slot; select sets it.",
                        "Jumps, and confirms in menus with Flip. Jump and Flip together must keep one button Cancel does not use, or menus could not be confirmed.",
                        "Uses your Pixl, and backs out of menus. Its last button cannot be cleared. A button shared with Confirm only backs out.",
                        "Flips between 2D and 3D, works Tippi (right stick aims), and confirms in menus with Jump.",
                        "Stylish moves and breaking free. Shaking the controller always works, even with no button set.",
                        "", "",
                        "Opens the pause menu. Its last button cannot be cleared.",
                        "A short press opens the controls panel. Holding physical Minus opens Options, whatever this row says.",
                    };
#endif
                    row.help = capturing
                        ? SPM_TOUCH_UI ? "Press a button for this slot, or the one already in it to clear it. L3 click restores the default. Tap the screen to cancel. Times out in 10 seconds."
                                       : "Press a button for this slot, or the one already in it to clear it. L3 click restores the default, R3 click cancels. Tap Minus, do not hold it. Times out in 10 seconds."
                        : g_controlsGuardAction == action && !g_controlsGuardNote.empty()
                              ? "Not changed: " + g_controlsGuardNote
                              : kRowHelp[action];
                    rows.push_back(row);
                }
            }
            rows.push_back({"Reset to defaults", "", [style](int d) {
                if (d == 0) ResetGamepadBindings(style);
            }, "Restore every action above to the built-in bindings."});
        }
#endif
    }
    return rows;
}

// Greedy word wrap, measured by the caller's own width function: splits text into pieces no
// wider than maxWidth layout units, breaking at spaces where it can (a single longer word
// is cut mid-word). The measurement is the caller's because two text paths draw in this
// file — the game font (GameLayout::MeasureText) and the ImGui fallback — and a wrap is
// only honest measured the way the text it wraps will be drawn.
std::vector<std::string> WrapTextLines(const std::string& line, float maxWidth,
                                       const std::function<float(const std::string&)>& widthOf) {
    std::vector<std::string> out;
    std::string cur;
    size_t i = 0;
    while (i < line.size()) {
        const size_t j = line.find(' ', i);
        std::string word = line.substr(i, j == std::string::npos ? std::string::npos : j - i);
        i = j == std::string::npos ? line.size() : j + 1;
        while (widthOf(word) > maxWidth && word.size() > 1) {  // a word wider than the card
            size_t cut = word.size() - 1;
            while (cut > 1 && widthOf(word.substr(0, cut)) > maxWidth) --cut;
            if (!cur.empty()) {
                out.push_back(cur);
                cur.clear();
            }
            out.push_back(word.substr(0, cut));
            word = word.substr(cut);
        }
        const std::string joined = cur.empty() ? word : cur + " " + word;
        if (!cur.empty() && widthOf(joined) > maxWidth) {
            out.push_back(cur);
            cur = word;
        } else {
            cur = joined;
        }
    }
    if (!cur.empty() || out.empty()) out.push_back(cur);
    return out;
}

// Splits one notice line into pieces no wider than maxWidth layout units at the given text
// size. The notices used to size their card from the one measured line, so a long line ran
// off both edges of the screen: the Prepare banner did exactly that on hardware (a
// screenshot, Nov 1).
std::vector<std::string> WrapNoticeLine(const GameLayout::Font& font, const std::string& line, float size,
                                        float maxWidth) {
    return WrapTextLines(line, maxWidth, [&](const std::string& s) {
        return GameLayout::MeasureText(font, GameLayout::Utf16(s), size);
    });
}

// The paper banner the title notices share: a cream card with an ink border, centred at
// yCentre layout units, its width clamped to the picture (half-width at most 310 of the 640
// layout units across) and its lines wrapped to fit, where the old code measured one line
// and let the card run as wide as the text. holdFraction > 0 fills that much of the card
// from the left in yellow (the Prepare hold-to-stop meter).
void DrawPaperNotice(const GameLayout::Font& font, const std::vector<std::string>& lines, float yCentre,
                     float holdFraction) {
    constexpr float kSize = 16.0f, kLineStep = 22.0f, kMaxHalfWidth = 310.0f;
    std::vector<std::string> wrapped;
    for (const std::string& line : lines)
        for (std::string& piece : WrapNoticeLine(font, line, kSize, 2.0f * kMaxHalfWidth - 36.0f))
            wrapped.push_back(std::move(piece));
    float textHalf = 0.0f;
    for (const std::string& piece : wrapped)
        textHalf = std::max(textHalf, GameLayout::MeasureText(font, GameLayout::Utf16(piece), kSize) * 0.5f);
    const float w = std::min(textHalf + 18.0f, kMaxHalfWidth);
    const float halfH = 11.0f * static_cast<float>(wrapped.size()) + 6.0f;
    ImDrawList* list = ImGui::GetForegroundDrawList();
    const GameLayout::View view = GameLayout::GameView();
    const float k = view.scale;
    const ImVec2 a(view.centerX - w * k, view.centerY - (yCentre + halfH) * k),
        b(view.centerX + w * k, view.centerY - (yCentre - halfH) * k);
    list->AddRectFilled(a, b, IM_COL32(255, 252, 240, 240), 10.0f * k);
    if (holdFraction > 0.0f) {  // the hold meter fills the card from the left
        list->AddRectFilled(a, ImVec2(a.x + (b.x - a.x) * holdFraction, b.y), IM_COL32(254, 230, 133, 200), 10.0f * k);
    }
    list->AddRect(a, b, IM_COL32(24, 18, 12, 255), 10.0f * k, 0, 3.0f * k);
    float y = yCentre + 11.0f * static_cast<float>(wrapped.size() - 1);
    for (const std::string& piece : wrapped) {
        GameLayout::DrawText(list, view, font, GameLayout::Utf16(piece), 0.0f, y, kSize, 0x18120CFFu, 0x18120CFFu,
                             1.0f, 1, 1);
        y -= kLineStep;
    }
}

// On the title screen, while a newer release is out: where to install it.
void DrawUpdateNotice() {
    if (g_optOpen || StartupScreenVisible() || Updater::GetState() != Updater::State::Available || SpmMapSweep::Seq() != 1) return;
    static const std::shared_ptr<GameLayout::Font> font = GameLayout::LoadFont("papermarioset_US.bfn");
    if (!GameLayout::FontReady(font.get())) return;
    DrawPaperNotice(*font, {"Update " + Updater::Latest() + " is out!  Hold Minus > Options > Game"}, -200.0f, 0.0f);
}

// The full-screen Prepare card (F6): while a sweep runs, the game has to keep drawing
// underneath, because its draws are what compile the shaders, but the player never asked to
// watch 426 warps. So, like SwitchWaker, cover the picture with an opaque card in the port's
// paper style (the startup screen's full-viewport pattern; cream and ink, the Controls
// panel's palette) and put the sweep's status on it. The Options menu still opens over it
// (HOME works during a sweep), and then the card steps aside for the menu.
void DrawPrepareCard(const SpmPrepareGraphics::Status& pg, bool finished, double elapsedSeconds) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->Size, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(1.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(255, 252, 240, 255));
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(24, 18, 12, 255));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration |
                                        ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoInputs |
                                        ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("Prepare Graphics", nullptr, kFlags)) {
        const float colW = viewport->Size.x * 0.6f;
        ImGui::SetCursorPos(ImVec2((viewport->Size.x - colW) * 0.5f, viewport->Size.y * 0.30f));
        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + colW);
        ImGui::SetWindowFontScale(1.6f);
        ImGui::TextUnformatted("Preparing graphics");
        ImGui::SetWindowFontScale(1.0f);
        ImGui::Spacing();
        if (finished) {
            ImGui::TextUnformatted(pg.message.empty() ? "Graphics are ready." : pg.message.c_str());
            if (pg.total > 0) ImGui::ProgressBar(1.0f, ImVec2(colW, 0.0f), "Done");
        } else {
            if (!pg.room.empty()) ImGui::TextUnformatted(pg.room.c_str());
            const float frac = pg.total > 0 ? static_cast<float>(pg.place) / static_cast<float>(pg.total) : 0.0f;
            char label[64];
            std::snprintf(label, sizeof(label), "%d of %d", pg.place, pg.total);
            ImGui::ProgressBar(frac, ImVec2(colW, 0.0f), label);
            ImGui::Spacing();
            char timing[96];
            const int elapsedMin = static_cast<int>(elapsedSeconds / 60.0);
            if (pg.minutesLeft > 0)
                std::snprintf(timing, sizeof(timing), "About %d min left, %d min in", pg.minutesLeft, elapsedMin);
            else if (elapsedMin > 0)
                std::snprintf(timing, sizeof(timing), "%d min in, working out how long is left", elapsedMin);
            else
                std::snprintf(timing, sizeof(timing), "Working out how long is left");
            ImGui::TextUnformatted(timing);
            ImGui::Spacing();
            ImGui::TextUnformatted("The game is building its effects ahead of play, so they do not "
                                   "stutter the first time you see them. This runs once; later starts "
                                   "reuse what it built.");
            ImGui::Spacing();
            ImGui::TextUnformatted((std::string(kPrepareStopHint) +
                                    ". Progress is kept, and it carries on from here next time.").c_str());
            if (pg.stopHold > 0.0f) ImGui::ProgressBar(pg.stopHold, ImVec2(colW, 0.0f), "Stopping");
        }
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
}

// Prepare graphics: while a sweep runs, the opaque full-screen card (DrawPrepareCard); while
// it waits for a save, a banner at the bottom of the picture; its end message for a while
// after; and, once, on the title screen of an install that never ran it, where to find it.
#if SPM_TOUCH_UI
// A swap button pressed before there is a hero or Pixl to pick: a word instead of nothing.
void DrawNothingToSwap() {
    if (Clock::now() >= g_nothingToSwapUntil || g_optOpen || g_radialOpen) return;
    static const std::shared_ptr<GameLayout::Font> font = GameLayout::LoadFont("papermarioset_US.bfn");
    if (!GameLayout::FontReady(font.get())) return;
    DrawPaperNotice(*font, {g_radialPendingPixl ? "No Pixl to swap to right now" : "No one to swap with yet"}, 150.0f, 0.0f);
}
#endif

// The banners share the update notice's paper style.
void DrawPrepareGraphicsNotice() {
    if (StartupScreenVisible()) return;
    const SpmPrepareGraphics::Status pg = SpmPrepareGraphics::GetStatus();

    // F8: the sweep's last room must not be the picture the player comes back to. Run 1 left
    // it drawn over the title, input not clearing it. Run 3 showed the subtler shape: the
    // title presented clean, but the first interaction (which starts the load sequence)
    // brought the black door room back on top, its door prompt later ghosting under a "Save
    // complete." box, while the player's input advanced the real sequence underneath the
    // whole time. So the room is a stale presented frame, not the game resuming in it, and
    // the finish has to keep the opaque card up until the title has genuinely displaced that
    // frame from the present chain. Counting a few presents at Seq() == 1 does not do it:
    // Seq() reads the guest's sequence variable, and run 3's log shows it flipping to title
    // 201 presented frames before the title sequence's first stage ran (frame 113424 against
    // 113625), with the first interaction 19 frames after that, so the old count of 3
    // released the card inside the transition. The hold below is counted in presented frames
    // from the real counter (g_presentedFrame), starts at the same flip, and runs past the
    // measured transition plus a settle of the title's own frames; leaving the title
    // sequence restarts it. The startup cover's minimum hold on the title card is the port's
    // precedent for settling on presented frames this way.
    constexpr uint64_t kFinishSettleFrames = 240;
    static bool s_wasRunning = false;
    static bool s_holdFinishCard = false;
    static bool s_finishSeqSeen = false;
    static uint64_t s_finishSeqFrame = 0;
    static double s_runStartTime = -1.0;  // ImGui time the current run was first seen (elapsed)
    if (pg.running) {
        s_wasRunning = true;
        s_holdFinishCard = false;
        s_finishSeqSeen = false;
        if (s_runStartTime < 0.0) s_runStartTime = ImGui::GetTime();
    } else {
        // pg.complete alone is not the trigger: it stays set after any earlier finished run,
        // so a later run stopped with B would arm this hold on a flag it did not earn. The
        // place count says this run itself reached the end.
        if (s_wasRunning && pg.complete && pg.total > 0 && pg.place >= pg.total) {
            s_holdFinishCard = true;
            s_finishSeqSeen = false;
        }
        s_wasRunning = false;
        s_runStartTime = -1.0;
    }
    if (s_holdFinishCard) {
        if (SpmMapSweep::Seq() == 1) {
            if (!s_finishSeqSeen) {
                s_finishSeqSeen = true;
                s_finishSeqFrame = g_presentedFrame;
            }
            if (g_presentedFrame - s_finishSeqFrame >= kFinishSettleFrames) s_holdFinishCard = false;
        } else {
            s_finishSeqSeen = false;
        }
    }
    const double elapsed = s_runStartTime >= 0.0 ? ImGui::GetTime() - s_runStartTime : 0.0;

    if (!g_optOpen && (pg.running || s_holdFinishCard)) {
        DrawPrepareCard(pg, s_holdFinishCard && !pg.running, elapsed);
        return;
    }
    if (g_optOpen) return;

    // The status message (above all the end-of-run "Graphics are ready") belongs to the title
    // screen, but this branch used to draw it on the message alone: the offer line below and
    // the update notice both gate on the title sequence, the message branch did not, and its
    // only lifetime bound is PublishStatus's 15 second clear, which runs from EndRun, before
    // the title is even reached. So whatever was left of those seconds landed on the next
    // screens: in run 3 the banner drew over the file name entry and into the save flow,
    // which run under the load sequence, not the title. Leaving the title therefore ends a
    // message for good (the latch below), and returning to the title inside the timer does
    // not revive it. A message is tracked by its text, so a new message starts unspent; a
    // message first seen away from the title (the save-copy failure at BeginRun, read by a
    // player standing in a map) is not spent and still draws.
    static std::string s_bannerMessage;
    static bool s_bannerSeenAtTitle = false;
    static bool s_bannerSpent = false;
    if (pg.message != s_bannerMessage) {
        s_bannerMessage = pg.message;
        s_bannerSeenAtTitle = false;
        s_bannerSpent = false;
    }
    if (!pg.message.empty()) {
        if (SpmMapSweep::Seq() == 1) s_bannerSeenAtTitle = true;
        else if (s_bannerSeenAtTitle) s_bannerSpent = true;
    }

    std::string line;
    if (pg.waiting) {
        line = "Prepare graphics starts once you load a save";
    } else if (!pg.message.empty() && !s_bannerSpent) {
        line = pg.message;
    } else if (SpmMapSweep::Seq() == 1 && SpmPrepareGraphics::ShouldOffer()) {
        line = SPM_TOUCH_UI ? "First time here?  Menu button > Game > Prepare graphics builds the effects ahead of play"
                            : "First time here?  Hold Minus > Options > Game > Prepare graphics builds the effects ahead of play";
    } else {
        return;
    }
    static const std::shared_ptr<GameLayout::Font> font = GameLayout::LoadFont("papermarioset_US.bfn");
    if (!GameLayout::FontReady(font.get())) return;
    DrawPaperNotice(*font, {line}, -150.0f, 0.0f);  // above the update notice
}

// SPM_TEST_REBIND=1 (tests): a virtual SDL gamepad is plugged in, Options > Controls > "Controller: Jump (2)" is
// selected, the pad's West button is pressed, and the new binding (shown and saved) is checked.
void RebindSelfTest() {
    static const bool on = std::getenv("SPM_TEST_REBIND") != nullptr;
    static int stage = 0, frames = 0;
    static SDL_JoystickID padId = 0;
    static SDL_Joystick* pad = nullptr;
    if (!on || stage < 0) return;
    ++frames;
    if (stage == 0) {
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.button_mask = 0xFFFFFFFFu;
        desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1u;
        desc.name = "Rebind test pad";
        padId = SDL_AttachVirtualJoystick(&desc);
        pad = padId ? SDL_OpenJoystick(padId) : nullptr;
        RT_LOGF(RT_TAG_RUNTIME, "rebind test: virtual pad %s\n", pad ? "attached" : SDL_GetError());
        stage = pad ? 1 : -1;
        frames = 0;
    } else if (stage == 1) {  // the game picks the pad up as a controller, then the row starts its capture
        int port = -1;  // a real controller may already be player 1: rebind the virtual pad's own port
        for (uint32_t p = 0; p < PAD_MAX_CONTROLLERS && port < 0; ++p) {
            const int index = PADGetIndexForPort(p);
            if (index >= 0 && PADGetSDLGamepadForIndex(static_cast<uint32_t>(index)) == SDL_GetGamepadFromID(padId)) port = int(p);
        }
        if (port >= 0) {
            g_controllerPort = port;
            for (const OptRow& row : OptionsRows(3))
                if (row.label == "Controller: Jump (2)") row.step(0);
            RT_LOGF(RT_TAG_RUNTIME, "rebind test: was %s, capturing %d\n", PadBindingLabel(PAD_BUTTON_A).c_str(), g_optPadCapture);
            stage = g_optPadCapture >= 0 ? 2 : -1;
            frames = 0;
        } else if (frames > 600) {
            RT_LOGF(RT_TAG_RUNTIME, "rebind test: FAILED (the pad never reached a controller port)\n");
            stage = -1;
        }
    } else if (stage == 2) {
        PollOptionsCapture();
        if (frames == 10) SDL_SetJoystickVirtualButton(pad, SDL_GAMEPAD_BUTTON_WEST, true);
        if (g_optPadCapture < 0 || frames > 300) {
            SDL_SetJoystickVirtualButton(pad, SDL_GAMEPAD_BUTTON_WEST, false);
            const std::string now = PadBindingLabel(PAD_BUTTON_A);
            std::ifstream cfg(RuntimeConfigFile::ApplicationDataDirectory() / "Config.toml");
            const std::string text((std::istreambuf_iterator<char>(cfg)), {});
            const bool saved = text.find("west") != std::string::npos;  // [controller] jump = "west"
            RT_LOGF(RT_TAG_RUNTIME, "rebind test: %s (Jump is now %s, saved %s)\n",
                    now.rfind("West", 0) == 0 && saved ? "PASSED" : "FAILED", now.c_str(), saved ? "yes" : "no");
            stage = -1;
        }
    }
}

void HandleOptionsInput() {
    PollOptionsCapture();
    const uint32_t ev = g_optEvents.exchange(0);
    if (OptionsCapturing()) return;  // the key or button pressed belongs to the capture
    if (g_optQuitPrompt) {
        if (ev & (kOptLeft | kOptRight | kOptUp | kOptDown)) g_optQuitChoice ^= 1;
        if (ev & kOptBack) g_optQuitPrompt = false;
        if (ev & kOptConfirm) {
#if SPM_TOUCH_UI
            if (g_optQuitChoice == 0) TouchSettings::Ask(TouchSettings::Request::QuitToLauncher);
#else
            if (g_optQuitChoice == 0) ExitForAuroraWindowClose();
#endif
            g_optQuitPrompt = false;
        }
        return;
    }
    if (g_optResetPrompt) {
        if (ev & (kOptLeft | kOptRight | kOptUp | kOptDown)) g_optResetChoice ^= 1;
        if (ev & kOptBack) g_optResetPrompt = false;
        if (ev & kOptConfirm) {
            if (g_optResetChoice == 0) ResetAllSettings();
            g_optResetPrompt = false;
        }
        return;
    }
    if (ev & kOptBack) {
        SetOptionsOpen(false);
        return;
    }
    // The pad's shoulders change page from anywhere, not just from the tab strip. The row
    // follows into the new page, clamped to its length; on the strip (-1) it stays on the strip.
    if (ev & (kOptPrevTab | kOptNextTab)) {
        g_optTab = Cycle(g_optTab, (ev & kOptPrevTab) ? -1 : 1, kOptTabCount);
        const int newCount = static_cast<int>(OptionsRows(g_optTab).size());
        if (g_optRow >= newCount) g_optRow = newCount - 1;
    }
    const std::vector<OptRow> rows = OptionsRows(g_optTab);
    const int count = static_cast<int>(rows.size());
    // Section headings are titles, not rows: Up and Down step over them,
    // so the selection only ever rests on a row that can be used.
    const auto isHeading = [&rows, count](int i) {
        return i >= 0 && i < count && rows[static_cast<size_t>(i)].heading;
    };
    // Row -1 is the tab strip.
    if (ev & kOptUp) {
        int r = g_optRow <= -1 ? count - 1 : g_optRow - 1;
        while (isHeading(r)) --r;
        g_optRow = r;
    }
    if (ev & kOptDown) {
        int r = g_optRow >= count - 1 ? -1 : g_optRow + 1;
        while (isHeading(r)) ++r;
        g_optRow = r >= count ? -1 : r;
    }
    const int dir = (ev & kOptLeft) ? -1 : (ev & kOptRight) ? 1 : 0;
    if (g_optRow < 0) {
        if (dir != 0) g_optTab = Cycle(g_optTab, dir, kOptTabCount);
        if (ev & kOptConfirm) g_optRow = 0;
        return;
    }
    g_optRow = std::min(g_optRow, count - 1);
    if (isHeading(g_optRow)) {
        // A clamp above (a shorter page after a tab switch) can leave the
        // selection resting on a heading: settle it on the next usable
        // row, or the previous one when the heading ends the page.
        int r = g_optRow;
        while (r < count && isHeading(r)) ++r;
        if (r >= count) {
            r = g_optRow;
            while (r >= 0 && isHeading(r)) --r;
        }
        g_optRow = std::max(r, 0);
    }
#if SPM_PORT_UI
    // A moved selection cancels a pending Clear shader cache confirmation: the second press
    // only counts while the same row stays selected (closing the menu cancels it too, in
    // SetOptionsOpen). Runs before the row step below, so the confirming press itself, which
    // does not move the selection, still lands.
    if (g_clearCacheState == 1 && (g_optTab != g_clearCacheArmTab || g_optRow != g_clearCacheArmRow))
        g_clearCacheState = 0;
#endif
    const OptRow& row = rows[static_cast<size_t>(g_optRow)];
    if (row.cells) {
        // A table row (the gamepad bindings): left and right move the cell
        // focus between the row's two slots, clamped at either end, and
        // never start a capture on their own; confirm captures the cell.
        g_optGamepadCol = std::clamp(g_optGamepadCol, 0, row.cellCount - 1);
        if (dir != 0) g_optGamepadCol = std::clamp(g_optGamepadCol + dir, 0, row.cellCount - 1);
    } else if (dir != 0 && !row.value.empty()) {
        row.step(dir);
    }
    if (ev & kOptConfirm) row.step(0);
}

#if SPM_PORT_UI
// The menu footer on Switch. The PC footer names the Wii Remote's buttons (A / 2, B / 1),
// which are not on a Switch pad. FilterMenuInput reads the Controls page's bindings (select
// on Jump / Confirm, back on Use a Pixl / Cancel), so the footer names those two rows' first
// slots as the Controls page shows them, and a remap never leaves it wrong.
std::string SwitchMenuFooter() {
    const int index = PADGetIndexForPort(static_cast<uint32_t>(g_controllerPort));
    auto* pad = index >= 0 ? PADGetSDLGamepadForIndex(static_cast<uint32_t>(index)) : nullptr;
    const int style = pad != nullptr ? VirtualRemote::PadStyleOf(pad) : 2;
    EnsureControlsUsable(style);
    const controls_model::Bindings b = BindingsFor(style);
    const auto labels = [style](const std::vector<std::string>& names) {
        std::string out;
        for (const std::string& n : names) {
            if (!out.empty()) out += "/";
            out += GamepadBindingLabel(n, style);
        }
        return out.empty() ? std::string("not set") : out;
    };
    // Live truth in both looks: Confirm is Jump plus Flip minus anything
    // Cancel also carries (Back wins a shared press), L/R page, and held
    // Minus closes. No Switch button maps to HOME here.
    return "Up/Down choose   " + labels(controls_model::DistinctConfirm(b)) + " select   " +
           labels(b[controls_model::kPixl]) + " back   L/R pages   hold Minus close";
}
#endif

#if SPM_TOUCH_UI
// ---- Options worked with a finger (options_touch.h): the same rows and selection as the pad menu,
// drawn as the side or the full page. The app hands every finger over while a menu is up.
struct TouchSample {
    int id;
    options_touch::Phase phase;
    float x, y;  // fractions of the screen
    double at;
};
std::mutex g_touchMutex;
std::vector<TouchSample> g_touchQueue;             // the app's UI thread fills it
std::atomic<int> g_touchFingers{0};                // fingers on the glass while a menu has them
std::atomic<float> g_touchInsetL{0.0f}, g_touchInsetR{0.0f};
std::atomic<int> g_touchSwap{0};                   // 1 character, 2 Pixl: asked for by the on-screen buttons
std::atomic<uint32_t> g_overlayState{4};           // OverlayBits(), for the app; the cover is up at first
options_touch::Gestures g_optTouch;

double TouchNow() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

std::vector<options_touch::Row> TouchRows(const std::vector<OptRow>& rows) {
    std::vector<options_touch::Row> out;
    out.reserve(rows.size());
    for (const OptRow& r : rows) {
        options_touch::Row row;
        row.label = r.label;
        row.value = r.value;
        row.help = r.help;
        row.heading = r.heading;
        row.press = r.press;
        if (r.cells) {
            row.cellCount = r.cellCount;
            row.cells[0] = r.value;
            row.cells[1] = r.value2;
            row.cells[2] = r.value3;
            for (int c = 0; c < 3; ++c) {
                row.cellTokens[c] = r.cellTokens[c];
                row.cellNotes[c] = r.cellNotes[c];
            }
            row.cellStyle = r.cellStyle;
        }
        out.push_back(std::move(row));
    }
    return out;
}

const std::shared_ptr<GameLayout::Font>& TouchFont() {
    static const std::shared_ptr<GameLayout::Font> font = GameLayout::LoadFont("papermarioset_US.bfn");
    return font;
}

// Text for the touch pages, in pixels: the game's own font once it has loaded, ImGui's until then.
float TouchMeasure(const std::string& text, float size) {
    const GameLayout::Font* font = TouchFont().get();
    if (GameLayout::FontReady(font)) return GameLayout::MeasureText(*font, GameLayout::Utf16(text), size);
    return ImGui::GetFont()->CalcTextSizeA(size * 0.9f, FLT_MAX, 0.0f, text.c_str()).x;
}

// The FPS counter: just the number, outlined so it reads over any scene, with a dot that turns orange when the
// game falls behind (the look picked on Dec 28). Top right, below the screen's rounded corner and right of the
// game's coins; a camera cutout sits halfway down the short edge, well below it. Sizes are for a picture 1080
// high. On the background list, so the start-up cover and Options go over it.
void DrawFpsNumber() {
    static fps_counter::Readout s_readout;
    if (!g_showFps) {
        s_readout = {};
        return;
    }
    AuroraPresentTiming timing{};
    aurora_get_present_timing(&timing);
    const uint32_t made = aurora_get_frame_interpolation_fps();  // after the screen's own limit; 0 when off
    s_readout.Update(timing.framesPerSecond, timing.effectiveFramesPerSecond, made > 60 ? made : 60,
                     timing.sampleCount > 0, int64_t(TouchNow() * 1000.0));
    const ImVec2 size = ImGui::GetMainViewport()->Size;
    const float k = size.y / 1080.0f;
    if (k <= 0.0f) return;
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    const GameLayout::Font* font = TouchFont().get();
    const bool gameFont = GameLayout::FontReady(font);
    GameLayout::View pixels;  // screen pixels, y up from the top edge
    // Outlined text ending at `right`; returns where it starts.
    const auto Txt = [&](const std::string& text, float right, float y, float px, float outline) {
        const auto wide = GameLayout::Utf16(text);
        const float width = TouchMeasure(text, px), left = right - width;
        for (int i = 0; i <= 16; ++i) {  // sixteen steps of ink round it, then the white on top
            const float a = float(i) * 0.3926991f, dx = i < 16 ? std::cos(a) * outline : 0.0f,
                        dy = i < 16 ? std::sin(a) * outline : 0.0f;
            const uint32_t rgba = i < 16 ? 0x18120CFFu : 0xFFFFFFFFu;
            if (gameFont) {
                GameLayout::DrawText(list, pixels, *font, wide, left + dx, -(y + dy), px, rgba, rgba, 1.0f, 0, 1);
            } else {
                list->AddText(ImGui::GetFont(), px * 0.9f, ImVec2(left + dx, y + dy - px * 0.45f),
                              i < 16 ? IM_COL32(24, 18, 12, 255) : IM_COL32(255, 255, 255, 255), text.c_str());
            }
        }
        return left;
    };
    float x = Txt("FPS", size.x - 58.0f * k, 101.0f * k, 32.0f * k, 5.0f * k);
    x = Txt(s_readout.shown < 0 ? "--" : std::to_string(s_readout.shown), x - 15.0f * k, 95.0f * k, 58.0f * k, 6.0f * k);
    const ImVec2 dot(x - 32.0f * k, 98.0f * k);
    list->AddCircleFilled(dot, 15.0f * k, IM_COL32(24, 18, 12, 255), 32);
    list->AddCircleFilled(dot, 11.0f * k, s_readout.shown < 0 ? IM_COL32(150, 140, 125, 255)
                                          : s_readout.slow    ? IM_COL32(242, 140, 40, 255)
                                                              : IM_COL32(76, 176, 88, 255), 32);
}

options_touch::Screen TouchScreen() {
    const ImVec2 size = ImGui::GetMainViewport()->Size;
    return {size.x, size.y, g_touchInsetL.load() * size.x, g_touchInsetR.load() * size.x};
}

options_touch::State TouchState() {
    options_touch::State st;
    st.tabs = kOptTabs;
    st.tabCount = kOptTabCount;
    st.tab = g_optTab;
    st.row = g_optRow;
    st.cell = g_optGamepadCol;
    if (g_optQuitPrompt) {
        st.promptTitle = "Quit the game? Unsaved play is lost.";
        st.promptYes = "Quit";
        st.promptNo = "Cancel";
        st.promptChoice = g_optQuitChoice;
    } else if (g_optResetPrompt) {
        st.promptTitle = "Reset all settings?";
        st.promptYes = "Reset";
        st.promptNo = "Cancel";
        st.promptChoice = g_optResetChoice;
    }
    return st;
}

options_touch::Layout TouchLayout(const std::vector<options_touch::Row>& rows) {
    return options_touch::Compute(TouchScreen(), TouchSettings::Get(TouchSettings::kMenuFull) ? options_touch::Look::Full
                                                                                              : options_touch::Look::Side,
                                  TouchState(), rows, g_optTouch.Scroll(), g_optTouch.TabScroll(), TouchMeasure);
}

// What a finished touch asks for, through the same steps the pad's presses take.
void ApplyTouchEvent(const options_touch::Event& e, const std::vector<OptRow>& rows) {
    using options_touch::Event;
    const auto row = [&]() -> const OptRow* {
        return e.index >= 0 && e.index < int(rows.size()) && !rows[size_t(e.index)].heading ? &rows[size_t(e.index)] : nullptr;
    };
    switch (e.type) {
    case Event::Tab:
        if (e.index != g_optTab) g_optTouch.PageChanged();
        g_optTab = e.index;
        g_optRow = 0;
        while (g_optRow < int(OptionsRows(g_optTab).size()) - 1 && OptionsRows(g_optTab)[size_t(g_optRow)].heading) ++g_optRow;
        g_optTouchTab = g_optTab;
        g_optTouchRow = g_optRow;
        break;
    case Event::Select:
    case Event::Step:
    case Event::Confirm:
    case Event::Cell:
        if (const OptRow* r = row()) {
            if (g_clearCacheState == 1 && (g_optTab != g_clearCacheArmTab || e.index != g_clearCacheArmRow)) g_clearCacheState = 0;
            g_optRow = g_optTouchRow = e.index;
            if (e.type == Event::Step) r->step(e.arg);
            if (e.type == Event::Confirm) r->step(0);
            if (e.type == Event::Cell) {
                g_optGamepadCol = e.arg;
                r->step(0);
            }
        }
        break;
    case Event::Close: SetOptionsOpen(false); break;
    case Event::PromptYes:
        if (g_optQuitPrompt) TouchSettings::Ask(TouchSettings::Request::QuitToLauncher);
        if (g_optResetPrompt) ResetAllSettings();
        g_optQuitPrompt = g_optResetPrompt = false;
        break;
    case Event::PromptNo: g_optQuitPrompt = g_optResetPrompt = false; break;
    default: break;
    }
}

// The ring: a finger over a card picks it out, lifting there chooses it, a tap clear of the
// cards puts the ring away.
void RadialTouch(const TouchSample& t) {
    static bool s_onCard = false;
    const ImVec2 size = ImGui::GetMainViewport()->Size;
    const GameLayout::View view = GameLayout::GameView();
    const float x = (t.x * size.x - view.centerX) / view.scale, y = (view.centerY - t.y * size.y) / view.scale;
    const SpmRadial::Layout layout = SpmRadial::LayoutFor(g_radial.count);
    int card = std::fabs(x) <= SpmRadial::kCentreW / 2 && std::fabs(y) <= SpmRadial::kCentreH / 2 ? g_radialSel.highlighted : -1;
    for (int i = 0; i < g_radial.count; ++i) {
        const SpmRadial::Point p = SpmRadial::EntryPoint(g_radial.count, i);
        if (std::fabs(x - p.x) <= layout.plateW / 2 + 6.0f && std::fabs(y - p.y) <= layout.plateH / 2 + 6.0f) card = i;
    }
    if (t.phase == options_touch::Phase::Down) s_onCard = card >= 0;
    if (card >= 0) {
        g_radialSel.highlighted = card;
        g_radialSel.lastInputMs = RadialNowMs();
    }
    if (t.phase != options_touch::Phase::Up) return;
    if (card >= 0) ConfirmRadial();
    else if (!s_onCard) CancelRadial("tap outside");
}

// Once a frame, before the menus act on the pad: every finger since the last one.
void ProcessTouches() {
    std::vector<TouchSample> samples;
    {
        std::lock_guard<std::mutex> lock(g_touchMutex);
        samples.swap(g_touchQueue);
    }
    if (const int swap = g_touchSwap.exchange(0); swap != 0 && !g_optOpen && !g_radialOpen && !g_radialPending &&
                                                  !StartupScreenVisible() && !g_rebind.active) {
        if (g_stickClickRadial) BeginRadial(swap == 2, 0);
        else if (swap == 2) SpmMapSweep::CyclePixl();
        else SpmMapSweep::CycleCharacter();
    }
    const ImVec2 size = ImGui::GetMainViewport()->Size;
    if (size.y <= 0.0f) return;
    for (const TouchSample& t : samples) {
        if (g_optOpen) {
            if (OptionsCapturing()) {  // waiting for a controller's button: a tap calls it off
                if (t.phase == options_touch::Phase::Up && g_rebind.active) g_rebind.active = false;
                continue;
            }
            const std::vector<OptRow> rows = OptionsRows(g_optTab);
            const auto touchRows = TouchRows(rows);
            for (const auto& e : g_optTouch.Touch(t.id, t.phase, t.x * size.x, t.y * size.y, t.at, TouchLayout(touchRows), touchRows))
                ApplyTouchEvent(e, rows);
        } else if (g_radialOpen) {
            RadialTouch(t);
        }  // (a tap on the start-up cover does nothing: it lifts by itself)
    }
    if (g_optOpen && !OptionsCapturing()) {
        const std::vector<OptRow> rows = OptionsRows(g_optTab);
        const auto touchRows = TouchRows(rows);
        for (const auto& e : g_optTouch.Tick(TouchNow(), TouchLayout(touchRows), touchRows)) ApplyTouchEvent(e, rows);
    }
}

void DrawOptionsTouch() {
    const auto rows = TouchRows(OptionsRows(g_optTab));
    // A pad moved to another row or page: bring it into view.
    if (g_optTab != g_optTouchTab) {
        g_optTouch.PageChanged();
        g_optTouch.RevealTab(g_optTab, TouchLayout(rows));
        g_optTouchTab = g_optTab;
        g_optTouchRow = -2;
    }
    if (g_optRow != g_optTouchRow) {
        g_optTouch.Reveal(g_optRow, TouchLayout(rows));
        g_optTouchRow = g_optRow;
    }
    const options_touch::Layout layout = TouchLayout(rows);
    ImDrawList* list = ImGui::GetForegroundDrawList();
    const ImVec2 size = ImGui::GetMainViewport()->Size;
    if (layout.look == options_touch::Look::Full) list->AddRectFilled({0, 0}, size, IM_COL32(10, 16, 40, 150));
    options_touch::Pen pen;
    pen.list = list;
    pen.t = std::chrono::duration<float>(Clock::now() - g_optOpenedAt).count();
    pen.open = std::min(1.0f, pen.t * 6.0f);
    // A view of the whole screen, whatever shape the game's picture has.
    GameLayout::View view = GameLayout::GameView();
    view.centerX = size.x * 0.5f;
    view.centerY = size.y * 0.5f;
    view.scale = 1.0f;
    pen.measure = TouchMeasure;
    pen.text = [&](const std::string& s, float x, float y, float px, uint32_t rgba, int originH, float outline,
                   uint32_t outlineRgba) {
        const GameLayout::Font* font = TouchFont().get();
        if (!GameLayout::FontReady(font)) {
            const auto col = [](uint32_t c) { return IM_COL32(c >> 24, (c >> 16) & 255, (c >> 8) & 255, c & 255); };
            const ImVec2 sz = ImGui::GetFont()->CalcTextSizeA(px * 0.9f, FLT_MAX, 0.0f, s.c_str());
            list->AddText(ImGui::GetFont(), px * 0.9f, {x - sz.x * float(originH) * 0.5f, y - sz.y * 0.5f}, col(rgba), s.c_str());
            return;
        }
        const auto u = GameLayout::Utf16(s);
        const float lx = x - view.centerX, ly = view.centerY - y;
        for (int j = 0; outline > 0.0f && j < 12; ++j) {
            const float a = float(j) * 0.5236f;
            GameLayout::DrawText(list, view, *font, u, lx + std::cos(a) * outline, ly + std::sin(a) * outline, px,
                                 outlineRgba, outlineRgba, 1.0f, originH, 1);
        }
        GameLayout::DrawText(list, view, *font, u, lx, ly, px, rgba, rgba, 1.0f, originH, 1);
    };
    pen.iconWidth = [](const std::string& token, int style, float height) { return ButtonIconWidth(style, token, height); };
    pen.icon = [&](const std::string& token, int style, float x, float y, float height) {
        const auto at = [](float px, float py) { return ImVec2(px, -py); };  // the helper's y runs up
        return DrawButtonIcon(list, at, 1.0f, style, token, x, -y, height);
    };
    options_touch::Draw(pen, layout, TouchState(), rows, g_optTouch.PressedRow(), g_optTouch.PressedPart());
}
#endif

void DrawOptionsMenu() {
    if (!g_optOpen) return;
#if SPM_TOUCH_UI
    DrawOptionsTouch();
    return;
#endif
    static const std::shared_ptr<GameLayout::Font> font = GameLayout::LoadFont("papermarioset_US.bfn");
    const bool gameFont = GameLayout::FontReady(font.get());
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImDrawList* list = ImGui::GetForegroundDrawList();
    const GameLayout::View view = GameLayout::GameView();
    const float k = view.scale;
    const float t = std::chrono::duration<float>(Clock::now() - g_optOpenedAt).count();
    const float pop = std::min(1.0f, t * 6.0f);  // the card unfolds in a sixth of a second
    auto S = [&](float x, float y) { return ImVec2(view.centerX + x * k, view.centerY - y * k * pop); };
    auto Txt = [&](const std::string& s, float x, float y, float size, uint32_t rgba, int originH = 0, float outline = 0.0f,
                   uint32_t outlineRgba = 0x18120CFFu) {
        if (!gameFont) {
            const ImU32 col = IM_COL32(rgba >> 24, (rgba >> 16) & 255, (rgba >> 8) & 255, rgba & 255);
            const float px = size * k * 0.9f;
            const ImVec2 sz = ImGui::GetFont()->CalcTextSizeA(px, FLT_MAX, 0.0f, s.c_str());
            const ImVec2 p = S(x, y);
            list->AddText(ImGui::GetFont(), px, ImVec2(p.x - sz.x * originH * 0.5f, p.y - sz.y * 0.5f), col, s.c_str());
            return;
        }
        const auto u = GameLayout::Utf16(s);
        const float yy = y * pop;
        if (outline > 0.0f)
            for (int j = 0; j < 12; ++j) {
                const float a = j * 0.5236f;
                GameLayout::DrawText(list, view, *font, u, x + std::cos(a) * outline, yy + std::sin(a) * outline, size,
                                     outlineRgba, outlineRgba, 1.0f, originH, 1);
            }
        GameLayout::DrawText(list, view, *font, u, x, yy, size, rgba, rgba, 1.0f, originH, 1);
    };
    auto Box = [&](float x0, float y0, float x1, float y1, ImU32 fill, float round, float border = 4.0f,
                   ImU32 ink = IM_COL32(24, 18, 12, 255)) {
        list->AddRectFilled(S(x0, y0), S(x1, y1), fill, round * k);
        if (border > 0.0f) list->AddRect(S(x0, y0), S(x1, y1), ink, round * k, 0, border * k);
    };

    list->AddRectFilled(viewport->Pos, ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y),
                        IM_COL32(10, 16, 40, 150));
    // The Quit and Reset prompts, drawn over either look of the card.
    const auto DrawPrompts = [&] {
        if (g_optQuitPrompt) {
            Box(-200, 70, 200, -70, IM_COL32(255, 252, 240, 255), 16.0f, 6.0f);
            Txt("Quit to desktop?", 0, 32, 28.0f, 0x18120CFFu, 1);
            for (int i = 0; i < 2; ++i) {
                const float cx = i == 0 ? -90.0f : 90.0f;
                const bool sel = g_optQuitChoice == i;
                Box(cx - 70, -12, cx + 70, -52, sel ? IM_COL32(254, 230, 133, 255) : IM_COL32(236, 228, 210, 255), 12.0f,
                    sel ? 5.0f : 3.0f, sel ? IM_COL32(220, 60, 40, 255) : IM_COL32(24, 18, 12, 255));
                Txt(i == 0 ? "Quit" : "Cancel", cx, -32, 22.0f, 0x18120CFFu, 1);
            }
        }

        if (g_optResetPrompt) {
            Box(-200, 70, 200, -70, IM_COL32(255, 252, 240, 255), 16.0f, 6.0f);
            Txt("Reset all settings?", 0, 32, 28.0f, 0x18120CFFu, 1);
            for (int i = 0; i < 2; ++i) {
                const float cx = i == 0 ? -90.0f : 90.0f;
                const bool sel = g_optResetChoice == i;
                Box(cx - 70, -12, cx + 70, -52, sel ? IM_COL32(254, 230, 133, 255) : IM_COL32(236, 228, 210, 255), 12.0f,
                    sel ? 5.0f : 3.0f, sel ? IM_COL32(220, 60, 40, 255) : IM_COL32(24, 18, 12, 255));
                Txt(i == 0 ? "Reset" : "Cancel", cx, -32, 22.0f, 0x18120CFFu, 1);
            }
        }
    };
#if SPM_PORT_UI
    if (RuntimeConfigFile::MenuNotebook(SPM_TOUCH_UI)) {
        // The Notebook look (options_notebook.cpp): the same rows, selection and text
        // drawing as the card below, only laid out as a notebook page.
        const std::vector<OptRow> optRows = OptionsRows(g_optTab);
        std::vector<options_notebook::Row> nbRows;
        nbRows.reserve(optRows.size());
        for (const OptRow& r : optRows) {
            options_notebook::Row row;
            row.label = r.label;
            row.value = r.value;
            row.value2 = r.value2;
            row.help = r.help;
            row.heading = r.heading;
            row.cells = r.cells;
            row.value3 = r.value3;
            row.cellCount = r.cellCount;
            for (int c = 0; c < 3; ++c) {
                row.cellTokens[c] = r.cellTokens[c];
                row.cellNotes[c] = r.cellNotes[c];
            }
            row.cellStyle = r.cellStyle;
            nbRows.push_back(row);
        }
        options_notebook::Pen pen;
        pen.list = list;
        pen.centerX = view.centerX;
        pen.centerY = view.centerY;
        pen.k = k;
        pen.pop = pop;
        pen.t = t;
        pen.text = [&](const std::string& s, float x, float y, float size, uint32_t rgba, int originH, float outline,
                       uint32_t outlineRgba) { Txt(s, x, y, size, rgba, originH, outline, outlineRgba); };
        pen.measure = [&](const std::string& s, float size) {
            return gameFont ? GameLayout::MeasureText(*font, GameLayout::Utf16(s), size)
                            : ImGui::GetFont()->CalcTextSizeA(size * k * 0.9f, FLT_MAX, 0.0f, s.c_str()).x / k;
        };
        pen.iconWidth = [](const std::string& token, int style, float height) {
            return ButtonIconWidth(style, token, height);
        };
        pen.icon = [&](const std::string& token, int style, float x, float y, float height) {
            return DrawButtonIcon(list, S, k, style, token, x, y, height);
        };
        options_notebook::State st;
        st.tabs = kOptTabs;
        st.tabCount = kOptTabCount;
        st.tab = g_optTab;
        st.row = g_optRow;
        st.gamepadCol = g_optGamepadCol;
        st.plates = true;
        const std::string footer = SwitchMenuFooter();  // same live footer in both looks
        st.footer = footer.c_str();
        const std::string pageNote = g_controlsRepairNote.empty()
            ? "Select: set the highlighted slot. R3 click: cancel. L3 click: back to default."
            : g_controlsRepairNote;
        if (g_optTab == 3) st.pageNote = pageNote.c_str();
        options_notebook::Draw(pen, st, nbRows);
        DrawPrompts();
        return;
    }
#endif
    const float hw = 340.0f, top = 196.0f, bottom = -212.0f;
    Box(-hw + 12, top - 12, hw + 12, bottom - 12, IM_COL32(0, 0, 0, 90), 18.0f, 0.0f);   // shadow
    Box(-hw, top, hw, bottom, IM_COL32(255, 252, 240, 255), 18.0f, 6.0f);              // the paper card
    for (float ly = top - 108.0f; ly > bottom + 70.0f; ly -= 33.0f)                     // ruled lines
        list->AddLine(S(-hw + 18, ly), S(hw - 18, ly), IM_COL32(170, 200, 230, 90), 2.0f * k);
    // Title tab, like the game's menu headers.
    Box(-hw + 20, top + 30, -hw + 230, top - 22, IM_COL32(255, 214, 64, 255), 14.0f, 5.0f);
    Txt("Options", -hw + 125, top + 4, 34.0f, 0xFFFFFFFFu, 1, 2.5f);

    // Text no wider than `maxW` layout units: the size shrinks to fit.
    auto Fit = [&](const std::string& text, float size, float maxW) {
        if (!gameFont) return size;
        const float w = GameLayout::MeasureText(*font, GameLayout::Utf16(text), size);
        return w > maxW ? size * maxW / w : size;
    };
    // Tabs.
    const float tabW = (2 * hw - 60.0f) / kOptTabCount, tabY = top - 58.0f;
    for (int i = 0; i < kOptTabCount; ++i) {
        const float x0 = -hw + 30 + i * tabW;
        const bool sel = i == g_optTab;
        const bool focus = sel && g_optRow < 0;
        Box(x0 + 4, tabY + 20, x0 + tabW - 4, tabY - 20, sel ? IM_COL32(254, 230, 133, 255) : IM_COL32(236, 228, 210, 255),
            12.0f, focus ? 5.0f : 3.0f, focus ? IM_COL32(220, 60, 40, 255) : IM_COL32(24, 18, 12, 255));
        Txt(kOptTabs[i], x0 + tabW * 0.5f, tabY, Fit(kOptTabs[i], 22.0f, tabW - 16.0f), sel ? 0x18120CFFu : 0x6A5A48FFu, 1);
    }

    const std::vector<OptRow> rows = OptionsRows(g_optTab);
    // The selected row's help, wrapped at its full size before the rows are
    // placed, because the rows give up whatever room the wrapped block takes.
    // Help used to be drawn as one line with the font shrunk until the whole
    // string fit the card, so a long help rendered far too small to read.
    // Wrapped at the full 15 most helps take up to four lines; the block
    // stacks upward from the one-line position, so a short help sits exactly
    // where it always did. If a help needs more than six lines the whole
    // block steps down a point at a time, to a floor of 9. The Diagnostics
    // helps run to a thousand characters, and they still needed more lines
    // than that at the floor, so the old code fell back to the shrunk
    // one-liner and they rendered at a few points (seen on hardware, Nov 7). There
    // is no shrunk fallback any more: past six lines the block simply takes
    // the lines it needs at the floor size, and the rows give up the room.
    const std::string help = g_optRow >= 0 && g_optRow < int(rows.size()) ? rows[static_cast<size_t>(g_optRow)].help
                                                                     : "Left and right pick a page.";
    constexpr float kHelpSize = 15.0f, kHelpLineStep = 20.0f;
    const float kHelpMaxW = 2 * hw - 40.0f;  // not constexpr: hw is a runtime value
    constexpr int kHelpMaxLines = 6;
    auto helpWidth = [&](const std::string& s, float size) {
        // Measured the way Txt will draw it: the game font's own measure, or
        // the fallback's CalcTextSizeA at the pixel size Txt asks for, back
        // in layout units (the plate labels above convert the same way).
        return gameFont ? GameLayout::MeasureText(*font, GameLayout::Utf16(s), size)
                        : ImGui::GetFont()->CalcTextSizeA(size * k * 0.9f, FLT_MAX, 0.0f, s.c_str()).x / k;
    };
    float helpSize = kHelpSize;
    std::vector<std::string> helpLines =
        WrapTextLines(help, kHelpMaxW, [&](const std::string& s) { return helpWidth(s, helpSize); });
    while (int(helpLines.size()) > kHelpMaxLines && helpSize > 9.0f) {
        helpSize -= 1.0f;
        helpLines = WrapTextLines(help, kHelpMaxW, [&](const std::string& s) { return helpWidth(s, helpSize); });
    }
    const int helpBlockLines = int(helpLines.size());
    const float helpRise = (helpBlockLines - 1) * kHelpLineStep;
    float rowsBottom = bottom + 76.0f + helpRise;
#if SPM_PORT_UI
    if (g_optTab == 3) rowsBottom = bottom + 104.0f + helpRise;  // the Controls page's footer line sits under the rows
#endif
    const float rowH = 33.0f, rowsTop = tabY - 50.0f;
    const int visible = std::max(1, int((rowsTop - rowsBottom) / rowH) + 1);
    static int first = 0;  // the first row shown: the list scrolls to keep the selected row in view
    if (g_optRow >= 0 && g_optRow < first) first = g_optRow;
    if (g_optRow >= first + visible) first = g_optRow - visible + 1;
    first = std::clamp(first, 0, std::max(0, int(rows.size()) - visible));
    float y = rowsTop;
    for (int i = first; i < int(rows.size()) && i < first + visible; ++i, y -= rowH) {
        const OptRow& row = rows[static_cast<size_t>(i)];
        if (row.heading) {
            // A section heading: a title on the page, with no value, no
            // arrows and no selection. On Switch it sits outdented to the
            // card's margin in plain ink, so it reads as the page's
            // structure; the blue belongs to pressable rows alone.
#if SPM_PORT_UI
            Txt(row.label, -hw + 30, y, 20.0f, 0x18120CFFu, 0);
#else
            Txt(row.label, -hw + 56, y, 19.0f, 0x2A5AB0FFu, 0);
#endif
            continue;
        }
        const bool sel = i == g_optRow;
        const bool action = row.value.empty();
        // A Switch press-to-run row is drawn as a button (the plate in the
        // action branch below): its selection yellow and ink border live on
        // the plate itself, so the row-wide selection box and the pointing
        // cursor stay off it and the selection hugs the button instead of
        // running the width of the row. The cursor could not stay either:
        // its tip lands inside the plate's left edge, so the plate fill
        // would paint over it. Setting rows keep the box and cursor.
#if SPM_PORT_UI
        const bool plate = action && !row.cells;
#else
        const bool plate = false;
#endif
        if (sel && !plate) {
            Box(-hw + 22, y + 15, hw - 22, y - 15, IM_COL32(254, 230, 133, 255), 10.0f, 3.0f, IM_COL32(220, 160, 30, 255));
            const float bob = std::sin(t * 8.0f) * 3.0f;  // the pointing cursor
            list->AddTriangleFilled(S(-hw + 30 + bob, y + 9), S(-hw + 46 + bob, y), S(-hw + 30 + bob, y - 9),
                                    IM_COL32(220, 60, 40, 255));
        }
        const float labelW = action ? 2 * hw - 90.0f : 2 * hw - 330.0f;
        if (row.cells) {
            // The gamepad binding table: the action's name, then one cell
            // per slot in fixed columns, all a step smaller than the other
            // rows so the longest names and bind labels fit side by side
            // (Fit still shrinks a longer cell, a conflict note, into its
            // column). The focused cell wears the red outline the tab
            // strip uses for focus.
            // A paper tag per slot, the live input as its Kenney icon on
            // an ink chip where the set has truthful art (ZR is ZR, never
            // R), its text label where it does not, and never not set for
            // a bound input; a third tag only where a third input exists,
            // narrower so headings and rows stay.
            const bool three = row.cellCount > 2;
            const float cellCentres[3] = {three ? -40.0f : -5.0f, three ? 90.0f : 169.0f, 220.0f};
            const float cellW = three ? 124.0f : 166.0f;
            Txt(row.label, -hw + 56, y, Fit(row.label, 16.0f, three ? 150.0f : 190.0f), 0x18120CFFu, 0);
            const std::string cells[3] = {row.value, row.value2, row.value3};
            for (int c = 0; c < row.cellCount; ++c) {
                const bool unset = cells[c] == "not set";
                if (!unset) Box(cellCentres[c] - cellW / 2, y + 12, cellCentres[c] + cellW / 2, y - 12,
                                IM_COL32(250, 240, 210, 255), 6.0f, 2.0f);
                else for (float dx = -cellW / 2; dx < cellW / 2; dx += 12.0f) {
                    list->AddLine(S(cellCentres[c] + dx, y + 12), S(cellCentres[c] + std::min(dx + 7.0f, cellW / 2), y + 12), IM_COL32(110, 97, 82, 255), 1.5f * k);
                    list->AddLine(S(cellCentres[c] + dx, y - 12), S(cellCentres[c] + std::min(dx + 7.0f, cellW / 2), y - 12), IM_COL32(110, 97, 82, 255), 1.5f * k);
                }
                const float iconW = unset ? 0.0f : ButtonIconWidth(row.cellStyle, row.cellTokens[c], 22.0f);
                if (iconW > 0.0f) {
                    // The icon and its note as one centred group: a conflict
                    // or hand-edited extras are never dropped with the label.
                    const std::string& note = row.cellNotes[c];
                    float noteSize = 12.0f, noteW = note.empty() ? 0.0f : helpWidth(note, noteSize);
                    const float noteMax = cellW - 10.0f - iconW - 6.0f;
                    if (noteW > noteMax && noteW > 0.0f) {
                        noteSize *= noteMax / noteW;
                        noteW = helpWidth(note, noteSize);
                    }
                    const float groupW = iconW + (note.empty() ? 0.0f : 6.0f + noteW);
                    const float x = cellCentres[c] - groupW / 2;
                    DrawButtonIcon(list, S, k, row.cellStyle, row.cellTokens[c], x, y, 22.0f);
                    if (!note.empty()) Txt(note, x + iconW + 6.0f, y, noteSize, 0x18120CFFu, 0);
                } else {
                    Txt(cells[c], cellCentres[c], y, Fit(cells[c], 15.0f, cellW - 10.0f), unset ? 0x6E6152FFu : 0x18120CFFu, 1);
                }
                if (sel && c == g_optGamepadCol)
                    list->AddRect(S(cellCentres[c] - cellW / 2 - 3.0f, y + 15.0f), S(cellCentres[c] + cellW / 2 + 3.0f, y - 15.0f),
                                  IM_COL32(220, 60, 40, 255), 8.0f * k, 0, 3.0f * k);
            }
            continue;
        }
        if (action) {
#if SPM_PORT_UI
            // A press-to-run row is drawn as a button: a plate in the tab
            // strip's fills (the selection yellow when the row is selected,
            // the resting cream otherwise) with an ink border and an ink
            // label, so it reads as pressable at a glance and never as a
            // heading or a setting.
            const float size = Fit(row.label, 20.0f, labelW);
            const float textW = gameFont ? GameLayout::MeasureText(*font, GameLayout::Utf16(row.label), size)
                                         : ImGui::GetFont()->CalcTextSizeA(size * k * 0.9f, FLT_MAX, 0.0f, row.label.c_str()).x / k;
            Box(-hw + 42, y + 14, -hw + 70 + textW, y - 14,
                sel ? IM_COL32(254, 230, 133, 255) : IM_COL32(236, 228, 210, 255), 9.0f, 3.0f);
            Txt(row.label, -hw + 56, y, size, 0x18120CFFu, 0);
#else
            Txt(row.label, -hw + 56, y, Fit(row.label, 20.0f, labelW), 0x2A5AB0FFu, 0);
#endif
        } else {
            Txt(row.label, -hw + 56, y, Fit(row.label, 20.0f, labelW), 0x18120CFFu, 0);
            Txt(row.value, hw - 140, y, Fit(row.value, 20.0f, 180.0f), 0x18120CFFu, 1);
            const ImU32 arrow = sel ? IM_COL32(220, 60, 40, 255) : IM_COL32(150, 140, 120, 255);
            list->AddTriangleFilled(S(hw - 252, y), S(hw - 240, y + 9), S(hw - 240, y - 9), arrow);
            list->AddTriangleFilled(S(hw - 40, y + 9), S(hw - 28, y), S(hw - 40, y - 9), arrow);
        }
    }
    // More rows above or below.
    const ImU32 more = IM_COL32(150, 140, 120, 255);
    if (first > 0) list->AddTriangleFilled(S(-8, rowsTop + 26), S(8, rowsTop + 26), S(0, rowsTop + 36), more);
    if (first + visible < int(rows.size()))
        list->AddTriangleFilled(S(-8, y + rowH - 22), S(8, y + rowH - 22), S(0, y + rowH - 32), more);
    // What the selected row does, and the buttons. The help lines stack
    // upward from the one-line position (bottom + 50) by the rise the rows
    // already gave up, so the bottom line never moves.
    for (int i = 0; i < helpBlockLines; ++i)
        Txt(helpLines[static_cast<size_t>(i)], 0, bottom + 50.0f + helpRise - i * kHelpLineStep, helpSize,
            0x5A4A38FFu, 1);
#if SPM_PORT_UI
    if (g_optTab == 3) {
        // The Controls page's own footer, always on the page rather than
        // in a row's help: how the binding table works is the thing
        // players could not discover here before. It rides above the help
        // block, risen by the same amount the block rose.
        const std::string footer = g_controlsRepairNote.empty()
            ? "Select: set the highlighted slot. R3 click: cancel. L3 click: back to default."
            : g_controlsRepairNote;
        Txt(footer, 0, bottom + 78.0f + helpRise, Fit(footer, 14.0f, 2 * hw - 40.0f), 0x8A7A68FFu, 1);
    }
#endif
#if SPM_PORT_UI
    { const std::string f = SwitchMenuFooter(); Txt(f, 0, bottom + 22.0f, Fit(f, 14.0f, 2 * hw - 40.0f), 0x8A7A68FFu, 1); }
#else
    Txt("Up/Down choose   Left/Right change   A / 2 select   B / 1 / HOME close", 0, bottom + 22.0f, 14.0f, 0x8A7A68FFu, 1);
#endif

    DrawPrompts();
}
} // namespace

bool RadialMenuOpen() noexcept { return g_radialOpen.load(); }

void FilterMenuInput(uint32_t chan, WiiRemoteInput::KpadSample& sample) noexcept {
    if (chan != 0) return;
    // The radial first, and only the radial: while it is up nothing of the
    // pad reaches the game, pointer included, and the first sample after it
    // closes captures whatever the closing press is still holding, so A, B
    // and the rest stay suppressed until let go (spm_radial.h). With no
    // radial up and nothing suppressed this changes no sample, so Options
    // below keeps its own working freeze and input path exactly.
    const bool radialOpen = g_radialOpen.load();
    if (g_radialClosePending.exchange(false)) g_radialGuard.MenuClosed();
    g_radialGuard.Apply(radialOpen, sample.hold, sample.clHold, sample.pointerValid);
    if (radialOpen) return;
    constexpr uint32_t kLeft = 0x0001, kRight = 0x0002, kDown = 0x0004, kUp = 0x0008, kTwo = 0x0100, kOne = 0x0200,
                       kB = 0x0400, kA = 0x0800, kHome = 0x8000;
    const uint32_t hold = sample.hold;
    const uint32_t pressed = hold & ~g_optPrevHold;
    g_optPrevHold = hold;
    // The shoulders (L and R) never reach this filter as buttons of their own: the gamepad
    // layer spends them on its Minus and Shake actions, so no WPAD bit carries either one.
    // Read them off the pad directly, the way GamepadIntent reads its buttons. A real Wii
    // Remote is skipped: its shoulder-class inputs (the Nunchuk's C and Z, the Classic
    // Controller's own buttons) are already in the sample. Tracked every call, like the hold
    // bits above, so a press that starts before the menu opens does not leak in.
    static uint32_t s_prevShoulders = 0;
    uint32_t shoulders = 0;
    // Prepare graphics stops on a held B, but no gamepad action produces the Wii Remote's B
    // bit (GamepadIntent never sets it), so a pad's printed B is read here too, by the same
    // seat convention as RadialButton.
#if defined(__SWITCH__)
    constexpr SDL_GamepadButton kPadPrintedB = SDL_GAMEPAD_BUTTON_SOUTH;
#else
    constexpr SDL_GamepadButton kPadPrintedB = SDL_GAMEPAD_BUTTON_EAST;
#endif
    bool padStopHeld = false;
    int padCount = 0;
    SDL_JoystickID* padIds = SDL_GetGamepads(&padCount);
    for (int i = 0; padIds != nullptr && i < padCount; ++i) {
        SDL_Gamepad* pad = SDL_GetGamepadFromID(padIds[i]);
        if (pad == nullptr) pad = SDL_OpenGamepad(padIds[i]);
        if (pad == nullptr) continue;
        const WiiRemoteInput::Kind kind = WiiRemoteInput::KindForName(SDL_GetGamepadName(pad));
        if (kind == WiiRemoteInput::Kind::Remote || kind == WiiRemoteInput::Kind::RemoteWithNunchuk ||
            kind == WiiRemoteInput::Kind::RemoteWithClassic) {
            continue;
        }
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)) shoulders |= 1;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) shoulders |= 2;
        if (SDL_GetGamepadButton(pad, kPadPrintedB)) padStopHeld = true;
    }
    SDL_free(padIds);
    const uint32_t shoulderPressed = shoulders & ~s_prevShoulders;
    s_prevShoulders = shoulders;
    // Buttons that closed the menu stay away from the game until they are let go.
    g_optSuppress &= hold;
    if (pressed & kHome) {  // the game's own HOME Menu never opens: Options takes its place
        RequestOptionsToggle();
        g_optSuppress |= kHome;
    }
    {
        // Prepare graphics runs the game by itself: a held B stops it (the hold meter is on the
        // status card), HOME still opens Options, and nothing else reaches the game.
        const SpmPrepareGraphics::Status pg = SpmPrepareGraphics::GetStatus();
        if (pg.running) {
#if SPM_TOUCH_UI
            const bool fingerHeld = g_touchFingers.load() > 0 && !g_optOpen;
#else
            constexpr bool fingerHeld = false;
#endif
            SpmPrepareGraphics::NoteStopButton((hold & kB) != 0 || (padStopHeld && !g_optOpen) || fingerHeld);
            if (!g_optOpen) {
                sample.hold = 0;
                return;
            }
        } else {
            SpmPrepareGraphics::NoteStopButton(false);
        }
    }
    if (g_optOpen) {
        const bool upright = sample.hasNunchuk;
        const uint32_t dirs[4] = {upright ? kLeft : kUp, upright ? kRight : kDown, upright ? kUp : kRight,
                                  upright ? kDown : kLeft};
        static constexpr uint32_t kEv[4] = {kOptLeft, kOptRight, kOptUp, kOptDown};
        uint32_t ev = 0;
        const auto now = Clock::now();
        for (int i = 0; i < 4; ++i) {
            if (pressed & dirs[i]) {
                ev |= kEv[i];
                g_optRepeatAt[i] = now + std::chrono::milliseconds(400);
            } else if ((hold & dirs[i]) && now >= g_optRepeatAt[i]) {
                ev |= kEv[i];
                g_optRepeatAt[i] = now + std::chrono::milliseconds(90);
            }
        }
        // Collision precedence (controls_model.h): an input bound to both
        // Confirm (Jump/Flip) and Back (Pixl) only ever backs out, so a
        // shared press can never confirm and close in one sample.
        if (pressed & (kOne | kB)) ev |= kOptBack;
        else if (pressed & (kTwo | kA)) ev |= kOptConfirm;
        if (shoulderPressed & 1) ev |= kOptPrevTab;
        if (shoulderPressed & 2) ev |= kOptNextTab;
        g_optEvents |= ev;
        g_optSuppress |= hold;
    }
    sample.hold &= ~g_optSuppress;
}

void Draw() noexcept {
    if (RuntimeFrontend::Active()) return;
    PatchBootStrings();
    if (g_pmsMemoOn.load())
        PatchMessageStringsMemoised();
    else
        PatchMessageStrings();
    // Wait for the frame worker's DONE phase: it has replayed the previous frame's ImGui draw lists
    // and started the next ImGui frame, so all overlay callers can now safely issue ImGui commands.
    aurora_wait_for_frame_worker();
    // Also drive the Wii Remote rescan from here: PADRead runs it too, but this
    // runs once per presented frame whatever the game is doing (e.g. sitting in
    // its "communications interrupted" prompt without polling pads). Same guest
    // thread as PADRead, so no concurrent access to the scanner's state.
    WiiRemoteInput::Poll();
    ApplyConfiguredMappings();
    PersistDisplayModeIfChanged();
    UpdateCursorAutoHide();
    UpdateBootShaderState();
#if SPM_TOUCH_UI
    // Nothing to press on the phone's cover: the game is started for the player, straight to its title.
    NotifyStrapInputAccepted();
#endif
    if (!StartupScreenVisible()) {
        DrawShaderCompilationStatus();
    }
    NetplayUi::Draw();
    RebindSelfTest();
    if (g_optToggleRequest.exchange(false)) SetOptionsOpen(!g_optOpen);
#if SPM_TOUCH_UI
    ProcessTouches();
#endif
    if (g_optOpen) HandleOptionsInput();
    UpdateRadial();
    UpdateGameSpeed();
    DrawFpsOverlay();
#if SPM_TOUCH_UI
    DrawFpsNumber();
#endif
    DrawDebugHud();
    DrawMainWindow();
    DrawTopBar();
    DrawExitPrompt();
    controller_mapping_wizard::Draw();
    ApplyInputBlockState();
    DrawControlsPanel();
    DrawRadial();
    DrawOptionsMenu();
    DrawUpdateNotice();
    DrawPrepareGraphicsNotice();
#if SPM_TOUCH_UI
    DrawNothingToSwap();
#endif
    DrawStartupScreen();
#if SPM_TOUCH_UI
    g_overlayState = (g_optOpen ? 1u : 0u) | (g_radialOpen || g_radialPending ? 2u : 0u) |
                     (StartupScreenVisible() ? 4u : 0u) | (SpmPrepareGraphics::GetStatus().running ? 8u : 0u);
#endif
}

#if SPM_TOUCH_UI
void TouchInput(int id, int phase, float x, float y) noexcept {
    using options_touch::Phase;
    const Phase p = phase == 0 ? Phase::Down : phase == 1 ? Phase::Move : phase == 2 ? Phase::Up : Phase::Cancel;
    if (p == Phase::Down) ++g_touchFingers;
    if ((p == Phase::Up || p == Phase::Cancel) && g_touchFingers > 0) --g_touchFingers;
    std::lock_guard<std::mutex> lock(g_touchMutex);
    if (g_touchQueue.size() < 512) g_touchQueue.push_back({id, p, x, y, TouchNow()});
}
void SetTouchInsets(float left, float right) noexcept {
    g_touchInsetL = std::clamp(left, 0.0f, 0.2f);
    g_touchInsetR = std::clamp(right, 0.0f, 0.2f);
}
void MenuButton() noexcept {
    // Back steps out of a prompt or a page; anywhere else it opens Options.
    if (g_overlayState.load() & 1u) g_optEvents |= kOptBack;
    else if (g_overlayState.load() & 2u) g_radialCancelRequest = true;
    else RequestOptionsToggle();
}
void QuickSwap(bool pixl) noexcept { g_touchSwap = pixl ? 2 : 1; }
uint32_t OverlayState() noexcept { return g_overlayState.load(); }
#endif

bool StartupScreenVisible() noexcept {
    // The cover also stays up through the game's own boot sequence (Seq 0, the Wii Remote
    // strap/sideways screen): on Switch that screen is meaningless, so the card covers it and
    // lifts onto the title screen instead (decided Nov 1). The press that dismisses
    // the card is not swallowed (frame_input only notifies), so the game still gets the A/2
    // press it waits for and advances underneath.
    return !g_strapInputAccepted.load(std::memory_order_acquire) ||
           !g_bootShadersReady.load(std::memory_order_acquire) ||
           g_presentedFrame < g_startupDismissFrame.load(std::memory_order_relaxed) ||
           g_presentedFrame < kTitleCardMinHoldFrames ||
           SpmMapSweep::Seq() == 0;
}

void NotifyStrapInputAccepted() noexcept {
    bool expected = false;
    if (g_strapInputAccepted.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        g_startupDismissFrame.store(g_presentedFrame + kStrapTransitionCoverFrames,
                                    std::memory_order_release);
    }
}

uint32_t StartupAutoPressBits() noexcept {
    // The cover's start press reaches the game, but the game's logo sequence (Seq 0) only
    // skips a stage on a press made while that stage is listening, one stage per press. A
    // single A therefore did nothing visible: the cover stayed up and the boot ran on to
    // its own timeout. Once the player has pressed start, tap A and 2 for the game (four
    // frames down, four up, so each tap is a fresh press) until the sequence reaches the
    // title. The taps stop the moment Seq leaves 0, so the title screen never sees one.
    if (!g_strapInputAccepted.load(std::memory_order_acquire) || SpmMapSweep::Seq() != 0) return 0;
    constexpr uint32_t kWpadA = 0x0800u, kWpadTwo = 0x0100u;
    return (g_presentedFrame / 4) % 2 == 0 ? (kWpadA | kWpadTwo) : 0u;
}

void AdvancePresentedFrame() noexcept { ++g_presentedFrame; }
uint64_t PresentedFrames() noexcept { return g_presentedFrame; }
} // namespace settings_overlay
