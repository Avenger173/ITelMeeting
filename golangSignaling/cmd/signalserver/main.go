package main

import (
	"context"
	"log"
	"net"
	"net/http"
	"os"
	"os/signal"
	"syscall"
	"time"

	"golangsignaling/internal/config"
	"golangsignaling/internal/server"
	"golangsignaling/internal/storage"
)

func main() {
	cfg, err := config.Load()
	if err != nil {
		log.Fatalf("load config failed: %v", err)
	}
	log.Printf("[Config] loaded %s", cfg.StartupSummary())

	store, err := storage.OpenMySQL(cfg)
	if err != nil {
		log.Fatalf("open mysql failed: %v", err)
	}
	defer store.Close()

	hub := server.NewHub(store, cfg.RTC)
	hub.ConfigureAI(cfg.AI)

	mux := http.NewServeMux()
	mux.HandleFunc("/healthz", func(w http.ResponseWriter, r *http.Request) {
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte("ok"))
	})
	mux.HandleFunc("/", hub.ServeWS)
	mux.HandleFunc("/agent/records", hub.ServeAgent)
	mux.HandleFunc("/agent/session", hub.ServeAgent)
	mux.HandleFunc("/ws", hub.ServeWS)

	srv := &http.Server{
		Addr:              cfg.ListenAddr(),
		Handler:           mux,
		ReadHeaderTimeout: 10 * time.Second,
	}

	servers := []*http.Server{srv}
	if cfg.RTC.Enabled && cfg.RTC.AdmissionEnabled {
		handler, err := hub.RTCAdmissionHandler()
		if err != nil {
			log.Fatalf("RTC admission setup failed: %v", err)
		}
		servers = append(servers, &http.Server{Addr: cfg.RTC.AdmissionListen, Handler: handler, ReadHeaderTimeout: 10 * time.Second})
	}
	// Bind every listener before serving, so a port collision cannot leave a
	// seemingly healthy business server without the required RTC admission gate.
	var listeners []net.Listener
	for _, server := range servers {
		listener, err := net.Listen("tcp", server.Addr)
		if err != nil {
			for _, opened := range listeners {
				_ = opened.Close()
			}
			log.Fatalf("listen failed: %v", err)
		}
		listeners = append(listeners, listener)
	}
	errCh := make(chan error, len(servers))
	for i, server := range servers {
		go func(s *http.Server, listener net.Listener) {
			log.Printf("Go service listening on %s", s.Addr)
			if err := s.Serve(listener); err != nil && err != http.ErrServerClosed {
				errCh <- err
			}
		}(server, listeners[i])
	}

	sigCh := make(chan os.Signal, 1)
	signal.Notify(sigCh, syscall.SIGINT, syscall.SIGTERM)

	select {
	case err := <-errCh:
		log.Fatalf("listen failed: %v", err)
	case sig := <-sigCh:
		log.Printf("shutdown signal received: %s", sig.String())
		ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
		defer cancel()
		for _, server := range servers {
			if err := server.Shutdown(ctx); err != nil {
				log.Printf("graceful shutdown failed: %v", err)
			}
		}
	}
}
