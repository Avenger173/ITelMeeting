package server

func (h *Hub) activateLogin(client *Client, state AuthState) string {
	h.mu.Lock()
	defer h.mu.Unlock()
	if client.closing {
		return "session_closed"
	}
	if client.auth.Authed && client.auth.User != state.User {
		return "already_authenticated"
	}
	for peer := range h.clients {
		if peer != client && !peer.closing && peer.auth.Authed && peer.auth.User == state.User {
			return "account_in_use"
		}
	}
	client.auth = state
	return ""
}
