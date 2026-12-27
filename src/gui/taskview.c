/* ngage-emu-gui: the tasks tab, the phone's processes and threads as the
 * Symbian kernel, or Linux, has them (tasks.h). */
#include "app.h"

#define LINE 160

static const char head[] = "  id  process / thread                          state      priority   CPU %    memory     stack      heap";

static const char *state_name(int state, char *buf, size_t cap)
{
    static const char *const names[] = { "", "suspended", "waiting", "mutex", "ready", "running", "dead" };
    if (state > 0 && state < (int)SDL_arraysize(names)) {
        return names[state];
    }
    SDL_snprintf(buf, cap, "state %d", state);
    return buf;
}

static const char *size_text(int bytes, char *buf, size_t cap)
{
    if (bytes < 0) {
        return "-";
    }
    SDL_snprintf(buf, cap, "%d KB", bytes / 1024);
    return buf;
}

static void task_text(const GuiClient *c, int i, char *out, size_t cap)
{
    const NgTask *t = &c->tasks.task[i];
    char state[16], cpu[16] = "-", memory[16], stack[16], heap[16];
    if (c->task_cpu[i] >= 0.0f) {
        SDL_snprintf(cpu, sizeof cpu, "%.1f", (double)c->task_cpu[i]);
    }
    if (t->state == NG_TASK_PROCESS) {
        SDL_snprintf(out, cap, "%4u  %-61s %7s %9s", (unsigned)t->id, t->name, cpu, size_text(t->bytes, memory, sizeof memory));
        return;
    }
    SDL_snprintf(out, cap, "%4u    %-40s%-10s %8d %7s %9s %9s %9s", (unsigned)t->id, t->name,
                 state_name(t->state, state, sizeof state), t->priority, cpu, size_text(t->bytes, memory, sizeof memory),
                 size_text(t->stack, stack, sizeof stack), size_text(t->heap, heap, sizeof heap));
}

static struct nk_color task_color(const NgTask *t)
{
    return gui_color(t->state == NG_TASK_PROCESS               ? GUI_TEXT
                     : t->current || t->state == NG_TASK_READY ? GUI_GOOD
                     : t->state == NG_TASK_DEAD                ? GUI_BAD
                                                               : GUI_MUTED);
}

static void copy_all(const GuiClient *c)
{
    const size_t cap = ((size_t)c->tasks.n + 1) * LINE;
    char *all = (char *)SDL_malloc(cap), line[LINE];
    int i;
    if (!all) {
        return;
    }
    SDL_snprintf(all, cap, "%s\n", head);
    for (i = 0; i < c->tasks.n; i++) {
        task_text(c, i, line, sizeof line);
        SDL_strlcat(all, line, cap);
        SDL_strlcat(all, "\n", cap);
    }
    SDL_SetClipboardText(all);
    SDL_free(all);
}

static void list(GuiApp *a, float height)
{
    struct nk_context *ctx = a->ctx;
    const GuiClient *c = &a->client;
    const struct nk_user_font *f = &a->mono_font->handle;
    const int line = (int)f->height + 3;
    const float width = f->width(f->userdata, f->height, "0", 1) * 112.0f;
    struct nk_list_view view;
    char text[LINE];
    int i;
    nk_style_push_vec2(ctx, &ctx->style.window.spacing, nk_vec2(4, 0));
    nk_layout_row_dynamic(ctx, height - 1.0f, 1);
    if (nk_list_view_begin(ctx, &view, "tasks", NK_WINDOW_BORDER, line, c->tasks.n + 1)) {
        nk_style_push_font(ctx, f);
        nk_layout_row_static(ctx, (float)line, (int)width, 1);
        for (i = view.begin; i < view.end && i <= c->tasks.n; i++) {
            if (!i) {
                nk_label_colored(ctx, head, NK_TEXT_LEFT, gui_color(GUI_MUTED));
                continue;
            }
            task_text(c, i - 1, text, sizeof text);
            nk_label_colored(ctx, text, NK_TEXT_LEFT, task_color(&c->tasks.task[i - 1]));
        }
        nk_style_pop_font(ctx);
        nk_list_view_end(&view);
    }
    nk_style_pop_vec2(ctx);
    nk_layout_row_dynamic(ctx, 1, 1);
}

/* The line at the top: how many, how busy, how much memory. */
static void summary(const GuiClient *c, char *out, size_t cap)
{
    const NgTasks *t = &c->tasks;
    char busy[32] = "";
    int threads = t->n;
    const int is_linux = t->os == NG_TASKS_LINUX;
    int i, processes = 0, kb = (int)(t->shared / 1024u);
    for (i = 0; i < t->n; i++) {
        if (t->task[i].state == NG_TASK_PROCESS) {
            processes += !is_linux || t->task[i].id; /* 0: the kernel */
            threads--;
            kb += (int)(SDL_max(t->task[i].bytes, 0) / 1024);
        } else if ((is_linux ? !t->task[i].id : !t->task[i].priority && !SDL_strcmp(t->task[i].name, "NULL")) && c->task_cpu[i] >= 0.0f) {
            SDL_snprintf(busy, sizeof busy, ", CPU %.0f%% busy", 100.0 - (double)c->task_cpu[i]);
        }
    }
    if (is_linux) {
        SDL_snprintf(out, cap, "Linux: %d processes, %d threads%s%s, %d KB", processes, threads, c->tasks_more ? " and more" : "", busy, kb);
        return;
    }
    SDL_snprintf(out, cap, "%d processes, %d threads%s%s, %d KB, %u of them shared", processes, threads,
                 c->tasks_more ? " and more" : "", busy, kb, (unsigned)(t->shared / 1024u));
}

void gui_tasks_tab(GuiApp *a)
{
    static const char note[] = "The phone's processes and their threads";
    struct nk_context *ctx = a->ctx;
    const GuiClient *c = &a->client;
    const int live = gui_live(a) && c->have_tasks;
    GuiCell cells[3];
    struct nk_rect where;
    char text[LINE];
    cells[0] = gui_fit(ctx, note);
    cells[1] = gui_fit(ctx, "Copy all");
    cells[2].min = 430;
    cells[2].max = GUI_GROW;
    gui_flow(ctx, GUI_ROW_H, cells, 3);
    where = gui_cell(ctx);
    nk_label(ctx, note, NK_TEXT_LEFT);
    gui_hint(ctx, where,
             c->tasks.os == NG_TASKS_LINUX && c->tasks.n ? "Read from the memory of Linux; nothing of the phone changes. CPU % is the share of the last second of the phone's time; interrupts "
                                                           "count for the thread they come in, and swapper runs when no other thread has anything to do. Memory is what a process has in "
                                                           "memory; what two of them share counts for both. A priority of 20 is the usual one, and less goes first."
                                                         : "Read from the Symbian kernel's memory; nothing of the phone changes. CPU % is the share of the last second of the phone's "
                                                           "time; interrupts and the radio side count for the thread they come in, and NULL runs when no other thread has anything to "
                                                           "do. Memory is what is committed: for a process its threads' stacks and heaps and its static data.");
    gui_cell(ctx);
    if (gui_button(ctx, "Copy all", live && c->tasks.n > 0)) {
        copy_all(c);
    }
    gui_cell(ctx);
    if (!live) {
        nk_label(ctx, "", NK_TEXT_LEFT);
        gui_note(ctx, gui_live(a) ? "Asking the phone" : "Start the phone to see what runs on it.", gui_color(GUI_MUTED));
        return;
    }
    if (!c->tasks.n) {
        nk_label(ctx, "", NK_TEXT_LEFT);
        gui_note(ctx, "Nothing to show: the phone's system is not up yet, or it keeps its tasks elsewhere (another firmware, or an older Linux image).", gui_color(GUI_MUTED));
        return;
    }
    summary(c, text, sizeof text);
    nk_label(ctx, text, NK_TEXT_LEFT);
    list(a, gui_left(a, 0.0f));
}
