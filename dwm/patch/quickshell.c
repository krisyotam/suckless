/* See LICENSE file for copyright and license details.
 * Monitor and tag integration for the external Quickshell bar.
 */
static Atom qsstate, qscommand;

static void
quickshellinit(void)
{
	qsstate = XInternAtom(dpy, "_DWM_QUICKSHELL_STATE", False);
	qscommand = XInternAtom(dpy, "_DWM_QUICKSHELL_COMMAND", False);
	quickshellstate();
}

static void
quickshellstate(void)
{
	static unsigned long *previous;
	static size_t previouslen;
	unsigned long *data;
	Monitor *m;
	Client *c;
	size_t count, i, len;
	unsigned int occupied, urgent;
	int layout;

	if (!qsstate)
		return;
	for (count = 0, m = mons; m; m = m->next)
		count++;
	len = 3 + count * 12;
	data = ecalloc(len, sizeof(*data));
	data[0] = 1;
	data[1] = NUMTAGS;
	data[2] = 12;
	for (i = 3, m = mons; m; m = m->next, i += 12) {
		occupied = urgent = 0;
		for (c = m->clients; c; c = c->next) {
			occupied |= c->tags;
			if (c->isurgent)
				urgent |= c->tags;
		}
		for (layout = 0; layout < LENGTH(layouts); layout++)
			if (&layouts[layout] == m->lt[m->sellt])
				break;
		data[i] = m->num;
		data[i + 1] = m->mx;
		data[i + 2] = m->my;
		data[i + 3] = m->mw;
		data[i + 4] = m->mh;
		data[i + 5] = m->tagset[m->seltags];
		data[i + 6] = occupied;
		data[i + 7] = urgent;
		data[i + 8] = layout;
		data[i + 9] = m->showbar;
		data[i + 10] = m->sel ? m->sel->win : None;
		data[i + 11] = m == selmon;
	}
	if (previouslen != len || memcmp(previous, data,
	    len * sizeof(*data))) {
		XChangeProperty(dpy, root, qsstate, XA_CARDINAL, 32,
		    PropModeReplace, (unsigned char *)data, len);
		free(previous);
		previous = data;
		previouslen = len;
	} else {
		free(data);
	}
}

static int
quickshellcommand(XClientMessageEvent *event)
{
	Monitor *m;
	Arg arg;
	long command, value;

	if (event->message_type != qscommand)
		return 0;
	if (event->window != root || event->format != 32)
		return 1;
	command = event->data.l[0];
	value = event->data.l[2];
	if (command < 1 || command > 6)
		return 1;
	for (m = mons; m && m->num != event->data.l[1]; m = m->next)
		;
	if (!m)
		return 1;
	if (m != selmon) {
		unfocus(selmon->sel, 0, NULL);
		selmon = m;
		focus(NULL);
	}
	arg.ui = (unsigned int)value & ((1u << NUMTAGS) - 1);
	switch (command) {
	case 1:
		if (arg.ui)
			view(&arg);
		break;
	case 2:
		if (arg.ui)
			toggleview(&arg);
		break;
	case 3:
		if (arg.ui)
			tag(&arg);
		break;
	case 4:
		if (arg.ui)
			toggletag(&arg);
		break;
	case 5:
		arg.i = value < 0 ? -1 : 1;
		cyclelayout(&arg);
		break;
	case 6:
		togglebar(NULL);
		break;
	}
	return 1;
}

static int
quickshellbar(Window win)
{
	Atom actual, appid, dock, type;
	unsigned char *data;
	unsigned long count, extra, i;
	int format, match;

	appid = XInternAtom(dpy, "_GTK_APPLICATION_ID", False);
	data = NULL;
	if (XGetWindowProperty(dpy, win, appid, 0, 64, False,
	    AnyPropertyType, &actual, &format, &count, &extra,
	    &data) != Success || !data)
		return 0;
	match = format == 8 && count == strlen(altbarclass)
	    && !memcmp(data, altbarclass, count);
	XFree(data);
	if (!match)
		return 0;
	type = netatom[NetWMWindowType];
	dock = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
	data = NULL;
	if (XGetWindowProperty(dpy, win, type, 0, 16, False,
	    XA_ATOM, &actual, &format, &count, &extra,
	    &data) != Success || !data)
		return 0;
	match = 0;
	if (format == 32)
		for (i = 0; i < count; i++)
			if (((Atom *)data)[i] == dock)
				match = 1;
	XFree(data);
	return match;
}
