/* 7-Zip menu for GNOME Files (Nautilus 43 and newer).
 *
 * Nautilus loads this module from its extensions-4 folder.  It only decides
 * which entries a selection gets and starts 7ziplx, so it stays small: a
 * mistake in here would take the file manager down with it.
 *
 * packaging/nautilus/7ziplx.py is the same menu for systems where this module
 * is not built.  tests/test_nautilus_extension.py keeps the two identical.
 */

#include <nautilus-extension.h>
#include <string.h>

#define PROGRAM "7ziplx"
#define SHORT_LABEL 40

typedef struct { GObject parent; } SevenZipLXMenu;
typedef struct { GObjectClass parent_class; } SevenZipLXMenuClass;

static void provider_iface_init (NautilusMenuProviderInterface *iface);
static GType seven_zip_lx_menu_get_type (void);

G_DEFINE_DYNAMIC_TYPE_EXTENDED (SevenZipLXMenu, seven_zip_lx_menu, G_TYPE_OBJECT, 0,
                                G_IMPLEMENT_INTERFACE_DYNAMIC (NAUTILUS_TYPE_MENU_PROVIDER,
                                                               provider_iface_init))

static const char *const archive_extensions[] = {
#define ARCHIVE_EXTENSION(name) name,
#include "../backend/ArchiveExtensions.inc"
#undef ARCHIVE_EXTENSION
  NULL
};

static gboolean
is_archive_extension (const char *extension)
{
  g_autofree char *lower = g_ascii_strdown (extension, -1);
  return g_strv_contains (archive_extensions, lower);
}

static gboolean
is_archive (const char *path)
{
  g_autofree char *name = g_path_get_basename (path);
  const char *dot = strrchr (name, '.');
  return dot != NULL && dot != name && is_archive_extension (dot + 1);
}

static gboolean
is_checksum_list (const char *path)
{
  g_autofree char *name = g_path_get_basename (path);
  return g_regex_match_simple ("(\\.(sha(256|512|384|224|1)|md5)(sums?)?|^(sha(256|512|384|224|1)|md5)sums?(\\.txt)?)$",
                               name, G_REGEX_CASELESS | G_REGEX_RAW, 0);
}

static char *
without (char *text, const char *pattern)
{
  g_autoptr (GRegex) regex = g_regex_new (pattern, G_REGEX_CASELESS | G_REGEX_RAW, 0, NULL);
  char *out = regex ? g_regex_replace_literal (regex, text, -1, 0, "", 0, NULL) : NULL;
  if (out == NULL)
    return text;
  g_free (text);
  return out;
}

/* "photos.tar.gz" -> "photos", "disk.7z.001" -> "disk" */
static char *
folder_name (const char *path)
{
  char *name = g_path_get_basename (path);
  name = without (name, "\\.part\\d+(?=\\.rar$)");
  name = without (name, "(\\.part\\d+)?\\.(\\d{3}|r\\d\\d|z\\d\\d)$");
  for (int i = 0; i < 4; ++i)
    {
      char *dot = strrchr (name, '.');
      if (dot == NULL || dot == name || !is_archive_extension (dot + 1))
        break;
      *dot = '\0';
    }
  if (*name == '\0')
    {
      g_free (name);
      name = g_strdup ("extracted");
    }
  return name;
}

/* The name that "Add to <name>.7z" uses, like the 7zipLX window. */
static char *
quick_name (GPtrArray *paths, gboolean first_is_folder)
{
  const char *first = g_ptr_array_index (paths, 0);
  if (paths->len > 1)
    {
      g_autofree char *folder = g_path_get_dirname (first);
      char *name = g_path_get_basename (folder);
      if (*name != '\0' && strcmp (name, "/") != 0 && strcmp (name, ".") != 0)
        return name;
      g_free (name);
      return g_strdup ("archive");
    }
  char *name = g_path_get_basename (first);
  char *dot = first_is_folder ? NULL : strrchr (name, '.');
  if (dot != NULL && dot != name)
    *dot = '\0';
  return name;
}

/* A file name for a menu label: readable, not too long, and with the
 * underscores doubled because GTK takes a single one for a mnemonic. */
static char *
menu_name (const char *name)
{
  g_autofree char *shown = g_filename_display_name (name);
  const glong length = g_utf8_strlen (shown, -1);
  if (length > SHORT_LABEL)
    {
      const glong half = SHORT_LABEL / 2 - 1;
      g_autofree char *head = g_utf8_substring (shown, 0, half);
      g_autofree char *tail = g_utf8_substring (shown, length - half, length);
      g_free (g_steal_pointer (&shown));
      shown = g_strconcat (head, "…", tail, NULL);
    }
  g_auto (GStrv) parts = g_strsplit (shown, "_", -1);
  return g_strjoinv ("__", parts);
}

static char *
local_path (NautilusFileInfo *file)
{
  g_autofree char *uri = nautilus_file_info_get_uri (file);
  if (uri == NULL || !g_str_has_prefix (uri, "file://"))
    {
      /* Recent and search results point at the real file. */
      g_free (uri);
      uri = nautilus_file_info_get_activation_uri (file);
      if (uri == NULL || !g_str_has_prefix (uri, "file://"))
        return NULL;
    }
  return g_filename_from_uri (uri, NULL, NULL);
}

static void
on_activate (NautilusMenuItem *item, gpointer user_data)
{
  char **argv = g_object_get_data (G_OBJECT (item), "7ziplx-argv");
  g_autoptr (GError) error = NULL;
  if (!g_spawn_async (NULL, argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, NULL, &error))
    g_warning ("Cannot start " PROGRAM ": %s", error->message);
}

/* arguments: a NULL-terminated list, placed before the paths. */
static void
add_item (NautilusMenu *menu, const char *id, const char *label, const char *tip,
          const char *const *arguments, GPtrArray *paths)
{
  g_autofree char *name = g_strconcat ("SevenZipLX::", id, NULL);
  g_autoptr (NautilusMenuItem) item = nautilus_menu_item_new (name, label, tip, NULL);
  g_autoptr (GStrvBuilder) argv = g_strv_builder_new ();
  g_strv_builder_add (argv, PROGRAM);
  for (; *arguments != NULL; ++arguments)
    g_strv_builder_add (argv, *arguments);
  for (guint i = 0; i < paths->len; ++i)
    g_strv_builder_add (argv, g_ptr_array_index (paths, i));
  g_object_set_data_full (G_OBJECT (item), "7ziplx-argv", g_strv_builder_end (argv),
                          (GDestroyNotify) g_strfreev);
  g_signal_connect (item, "activate", G_CALLBACK (on_activate), NULL);
  nautilus_menu_append_item (menu, item);
}

#define ARGS(...) ((const char *const[]) { __VA_ARGS__ __VA_OPT__ (,) NULL })

static GList *
get_file_items (NautilusMenuProvider *provider, GList *files)
{
  g_autofree char *program = g_find_program_in_path (PROGRAM);
  g_autoptr (GPtrArray) paths = g_ptr_array_new_with_free_func (g_free);
  gboolean first_is_folder = FALSE;
  gboolean archives = TRUE;
  gboolean lists = TRUE;

  if (program == NULL || files == NULL)
    return NULL;
  for (GList *l = files; l != NULL; l = l->next)
    {
      NautilusFileInfo *file = NAUTILUS_FILE_INFO (l->data);
      const gboolean folder = nautilus_file_info_is_directory (file);
      char *path = local_path (file);
      if (path == NULL)
        return NULL;
      if (paths->len == 0)
        first_is_folder = folder;
      g_ptr_array_add (paths, path);
      archives = archives && !folder && is_archive (path);
      lists = lists && !folder && is_checksum_list (path);
    }

  NautilusMenuItem *root = nautilus_menu_item_new ("SevenZipLX::Menu", "7-Zip",
                                                   "7zipLX archive actions", NULL);
  g_autoptr (NautilusMenu) menu = nautilus_menu_new ();
  nautilus_menu_item_set_submenu (root, menu);

  if (archives)
    {
      g_autofree char *to_folder = NULL;
      if (paths->len == 1)
        {
          g_autofree char *folder = folder_name (g_ptr_array_index (paths, 0));
          g_autofree char *shown = menu_name (folder);
          to_folder = g_strdup_printf ("Extract to \"%s/\"", shown);
          add_item (menu, "Open", "Open in 7zipLX", "Browse the archive", ARGS (), paths);
        }
      add_item (menu, "Extract", "Extract Files…", "Choose where and how to extract",
                ARGS ("--extract"), paths);
      add_item (menu, "ExtractHere", "Extract Here", "Extract into this folder",
                ARGS ("--extract-here"), paths);
      add_item (menu, "ExtractSmart", "Extract Here (Smart Folder)",
                "Create a folder only when the archive holds several items",
                ARGS ("--extract-smart"), paths);
      add_item (menu, "ExtractToFolder", to_folder ? to_folder : "Extract Each to Its Own Folder",
                "Extract into a new folder named after the archive",
                ARGS ("--extract-to-folder"), paths);
      add_item (menu, "Test", "Test Archive", "Check the archive for errors", ARGS ("--test"), paths);
    }
  if (lists)
    add_item (menu, "Verify", "Verify Checksums", "Check the listed files", ARGS ("--verify"), paths);

  g_autofree char *base = quick_name (paths, first_is_folder);
  g_autofree char *shown = menu_name (base);
  g_autofree char *to_7z = g_strdup_printf ("Add to \"%s.7z\"", shown);
  g_autofree char *to_zip = g_strdup_printf ("Add to \"%s.zip\"", shown);
  g_autofree char *to_tar = g_strdup_printf ("Add to \"%s.tar.gz\"", shown);
  add_item (menu, "Add", "Add to Archive…", "Choose the format and options", ARGS ("--add"), paths);
  add_item (menu, "Compress7z", to_7z, "Create a 7z archive",
            ARGS ("--compress", "--format", "7z"), paths);
  add_item (menu, "CompressZip", to_zip, "Create a zip archive",
            ARGS ("--compress", "--format", "zip"), paths);
  add_item (menu, "CompressTarGz", to_tar, "Create a compressed tar archive",
            ARGS ("--compress", "--format", "tar.gz"), paths);
  add_item (menu, "Hash", "Show Hashes…", "CRC32, MD5, SHA-1, SHA-256 and SHA-512",
            ARGS ("--hash"), paths);
  if (!lists)
    add_item (menu, "Checksum", "Create SHA-256 Checksum File", "List the hashes in a file next to the selection",
              ARGS ("--checksum", "sha256"), paths);

  return g_list_append (NULL, root);
}

static GList *
get_background_items (NautilusMenuProvider *provider, NautilusFileInfo *folder)
{
  return NULL;
}

static void
provider_iface_init (NautilusMenuProviderInterface *iface)
{
  iface->get_file_items = get_file_items;
  iface->get_background_items = get_background_items;
}

static void seven_zip_lx_menu_init (SevenZipLXMenu *self) {}
static void seven_zip_lx_menu_class_init (SevenZipLXMenuClass *klass) {}
static void seven_zip_lx_menu_class_finalize (SevenZipLXMenuClass *klass) {}

G_MODULE_EXPORT void
nautilus_module_initialize (GTypeModule *module)
{
  seven_zip_lx_menu_register_type (module);
}

G_MODULE_EXPORT void
nautilus_module_shutdown (void)
{
}

G_MODULE_EXPORT void
nautilus_module_list_types (const GType **types, int *count)
{
  static GType provided[1];
  provided[0] = seven_zip_lx_menu_get_type ();
  *types = provided;
  *count = G_N_ELEMENTS (provided);
}
