/* A stand-in for GNOME Files: loads an extension module, asks it for the menu
 * of a selection and prints it, one "label<TAB>argument<TAB>..." per line.
 *
 * nautilus_extension_host MODULE URI...            (a trailing "/" is a folder)
 */
#include <gmodule.h>
#include <nautilus-extension.h>
#include <stdio.h>

typedef struct { GObject parent; char *uri; gboolean folder; } HostFile;
typedef struct { GObjectClass parent_class; } HostFileClass;

static char *host_uri (NautilusFileInfo *file) { return g_strdup (((HostFile *) file)->uri); }
static gboolean host_is_directory (NautilusFileInfo *file) { return ((HostFile *) file)->folder; }

static void
host_file_iface_init (NautilusFileInfoInterface *iface)
{
  iface->get_uri = host_uri;
  iface->get_activation_uri = host_uri;
  iface->is_directory = host_is_directory;
}

static GType host_file_get_type (void);
G_DEFINE_TYPE_WITH_CODE (HostFile, host_file, G_TYPE_OBJECT,
                         G_IMPLEMENT_INTERFACE (NAUTILUS_TYPE_FILE_INFO, host_file_iface_init))
static void host_file_init (HostFile *self) {}
static void
host_file_finalize (GObject *object)
{
  g_free (((HostFile *) object)->uri);
  G_OBJECT_CLASS (host_file_parent_class)->finalize (object);
}
static void
host_file_class_init (HostFileClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = host_file_finalize;
}

typedef struct { GTypeModule parent; } HostModule;
typedef struct { GTypeModuleClass parent_class; } HostModuleClass;
static GType host_module_get_type (void);
G_DEFINE_TYPE (HostModule, host_module, G_TYPE_TYPE_MODULE)
static gboolean host_module_load (GTypeModule *module) { return TRUE; }
static void host_module_unload (GTypeModule *module) {}
static void host_module_init (HostModule *self) {}
static void
host_module_class_init (HostModuleClass *klass)
{
  G_TYPE_MODULE_CLASS (klass)->load = host_module_load;
  G_TYPE_MODULE_CLASS (klass)->unload = host_module_unload;
}

static void
print_items (GList *items)
{
  for (GList *l = items; l != NULL; l = l->next)
    {
      g_autofree char *label = NULL;
      g_autoptr (NautilusMenu) menu = NULL;
      g_object_get (l->data, "label", &label, "menu", &menu, NULL);
      printf ("%s", label);
      for (char **arg = g_object_get_data (l->data, "7ziplx-argv"); arg != NULL && *arg != NULL; ++arg)
        printf ("\t%s", *arg);
      printf ("\n");
      if (menu != NULL)
        {
          GList *children = nautilus_menu_get_items (menu);
          print_items (children);
          nautilus_menu_item_list_free (children);
        }
    }
}

int
main (int argc, char **argv)
{
  void (*initialize) (GTypeModule *) = NULL;
  void (*list_types) (const GType **, int *) = NULL;
  const GType *types = NULL;
  int count = 0;
  GList *files = NULL;

  GModule *library = argc > 1 ? g_module_open (argv[1], G_MODULE_BIND_LOCAL) : NULL;
  if (library == NULL || !g_module_symbol (library, "nautilus_module_initialize", (gpointer *) &initialize) ||
      !g_module_symbol (library, "nautilus_module_list_types", (gpointer *) &list_types))
    {
      fprintf (stderr, "cannot load the module: %s\n", g_module_error ());
      return 1;
    }
  GTypeModule *module = g_object_new (host_module_get_type (), NULL);
  g_type_module_use (module);
  initialize (module);
  list_types (&types, &count);
  if (count != 1)
    return 1;

  for (int i = 2; i < argc; ++i)
    {
      HostFile *file = g_object_new (host_file_get_type (), NULL);
      file->folder = g_str_has_suffix (argv[i], "/");
      file->uri = g_strndup (argv[i], strlen (argv[i]) - (file->folder ? 1 : 0));
      files = g_list_append (files, file);
    }
  g_autoptr (GObject) provider = g_object_new (types[0], NULL);
  GList *items = nautilus_menu_provider_get_file_items (NAUTILUS_MENU_PROVIDER (provider), files);
  print_items (items);
  nautilus_menu_item_list_free (items);
  g_list_free_full (files, g_object_unref);
  return 0;
}
