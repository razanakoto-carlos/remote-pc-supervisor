"use strict";

document.getElementById("login-form").addEventListener("submit", async (e) => {
  e.preventDefault();
  const err = document.getElementById("login-error");
  const btn = document.getElementById("login-btn");
  err.classList.add("hidden");
  btn.disabled = true;
  try {
    await api("/api/login", {
      method: "POST",
      body: { login: document.getElementById("login").value.trim(), password: document.getElementById("password").value },
    });
    location.href = "/index.html";
  } catch (ex) {
    err.textContent = ex.message;
    err.classList.remove("hidden");
  } finally {
    btn.disabled = false;
  }
});
